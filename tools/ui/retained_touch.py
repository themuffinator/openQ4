"""The touch variant's mobile-adapted menus (docs/dev/ui/interface-variants.md;
docs/dev/ui-visual-design.md sections 6, 13.2, 13.3, 13.6 and 13.7; roadmap
AND-04.3 and AND-04.4).

Every desktop menu lays out on the 720 dp view-height canvas, which on a
phone spans few of the device's own dp: a landscape phone gives about 0.57
physical dp to each canvas dp, a portrait one 0.43, so the desktop
compositions are too small to read or to touch there. The touch variant
replaces them with responsive layouts sized in the device's own dp that
preserve Quake 4's military-instrument craft (open 45-degree cut plates,
asymmetric chamfered cards, corner markers, directional washes and the
Marine, Strogg and Awakening visual families) across portrait phones (360 dp+),
landscape phones and tablets:

- touch buttons at least 52-56 dp tall, 16 dp Marine (or R_Strogg) labels that
  wrap cleanly, open leading/cut/bottom rails and corner markers;
- context cards (Continue save preview, current mission/match block, selected
  difficulty description, Quake 4 wordmark) so mobile menus carry the same
  identity and information as desktop;
- scrolling columns that never clip horizontally at 360 dp and flow 2-up on
  wider landscape phones and tablets;
- clean parent opacity mirroring across depart/subpage transitions so parent
  touch layers never bleed through behind child pages;
- dedicated no-canvas touch documents under guis/menu/touch/*.rui (where 1 dp
  is 1 physical dp) with touch-sized 46 dp choice popups, long-press tooltips
  and responsive touch modals."""
from __future__ import annotations

import contextlib
import copy
from dataclasses import dataclass

import build_retained_screens as b
from build_retained_screens import (OLIVE, ORANGE, U, Document, absolute, colour, font, group, keyword, label, length, number,
                                    path, picture, rgb, solid, stroke, track, typeface, vector, walk_nodes)

TARGET, PHYSICAL, TEXT, DEVICE = "view.target", "view.physical", "view.text", "view.device"
# The touch variant: the runtime's target (a 48 dp touch target in document
# dp) is positive there and 0 in every other variant.
TOUCH = {"op": ">", "args": [{"state": TARGET}, 0]}

COLUMN_DP = 440.0          # the menu column's widest, in the device's dp
MARGIN_DP = 12.0           # around the column (360 - 24 = 336 dp usable on narrow portrait phones)
PAD_DP = 15.0              # above and below a button's label
LINE_DP = 22.0             # a button label's line
LABEL_DP = 16.0            # a button label
GAP_DP = 10.0              # between buttons
TITLE_DP = 20.0            # a screen's title
HEADER_DP = 60.0           # a settings / subpage header
# 328 + 4 + 4 = 336 dp per item -> fits 1-up cleanly on a 360 dp phone (with 12 dp margins)
# and 2-up cleanly on 696 dp+ landscape phones and tablets.
ROW_W_DP, ROW_H_DP = 328.0, 56.0
VALUE_ROOM_DP = 148.0      # value column room in touch settings rows
# The settings dialogs (VR SETUP, FILES & STORAGE, VR PROFILE) are built a row
# and 10 dp either side wide inside touch_geometry(); on a 360 dp portrait
# phone they stand MODAL_EDGE_DP in from its edges.
SETTINGS_MODALS = ("vrSetupModal", "storageModal", "vrProfileModal")
MODAL_DP = ROW_W_DP + 20
MODAL_EDGE_DP = (360 - MODAL_DP) / 2
TOUCH_PAGES = {"game": "touch_game", "controls": "touch_controls", "audio": "touch_audio", "system": "touch_system",
               "mp_preferences": "touch_mp_preferences"}
FOOTER_PAD_DP = 10.0       # around a page footer's message and action


@dataclass(frozen=True)
class TouchTheme:
    """Visual family palette and geometry for touch menus (section 4 & 13.7)."""
    name: str
    face: str
    rail: str
    rail_bright: str
    rail_card: str
    marker: str
    hot: str
    value: str
    text: tuple
    text_dim: tuple
    text_disabled: tuple
    plate_bg: tuple
    card_bg: tuple
    header_bg: tuple
    backdrop_top: tuple
    backdrop_bottom: tuple
    strogg: bool = False
    awakening: bool = False


MARINE_THEME = TouchTheme(
    name="marine", face="marine",
    rail=OLIVE, rail_bright=b.RAIL_DARK, rail_card=b.RAIL_CARD, marker=b.MARKER,
    hot=ORANGE, value=b.VALUE,
    text=(1, 1, 1, 0.92), text_dim=(0.78, 0.82, 0.70, 0.82), text_disabled=(1, 1, 1, 0.35),
    plate_bg=(0.025, 0.032, 0.018, 0.90), card_bg=(0.02, 0.026, 0.014, 0.96), header_bg=(0.02, 0.026, 0.014, 0.94),
    backdrop_top=(0.068, 0.080, 0.040, 1.0), backdrop_bottom=(0.014, 0.018, 0.010, 1.0),
)
STROGG_THEME = TouchTheme(
    name="strogg", face="r_strogg",
    rail=b.ST_LINE, rail_bright=b.ST_LINE, rail_card=b.ST_LINE, marker=b.ST_LINE,
    hot=b.ST_SELECT, value=b.ST_SELECT,
    text=tuple(rgb(b.ST_READ, 0.94)), text_dim=tuple(rgb(b.ST_STATS, 0.86)), text_disabled=tuple(rgb(b.ST_READ, 0.35)),
    plate_bg=(0.048, 0.022, 0.012, 0.92), card_bg=(0.039, 0.018, 0.010, 0.97), header_bg=(0.039, 0.018, 0.010, 0.94),
    backdrop_top=(0.115, 0.046, 0.016, 1.0), backdrop_bottom=(0.022, 0.010, 0.005, 1.0),
    strogg=True,
)
AWAKENING_THEME = TouchTheme(
    name="awakening", face="marine",
    rail="#289EB7", rail_bright="#78DEFF", rail_card="#3AAAC4", marker="#289EB7",
    hot=ORANGE, value="#78DEFF",
    text=(0.933, 0.973, 1.0, 0.94), text_dim=(0.66, 0.79, 0.84, 0.85), text_disabled=(0.933, 0.973, 1.0, 0.35),
    plate_bg=(0.016, 0.055, 0.102, 0.92), card_bg=(0.014, 0.047, 0.088, 0.97), header_bg=(0.014, 0.047, 0.088, 0.94),
    backdrop_top=(0.035, 0.110, 0.170, 1.0), backdrop_bottom=(0.010, 0.034, 0.066, 1.0),
    awakening=True,
)


def theme_for(name: str) -> TouchTheme:
    if "_strogg" in name:
        return STROGG_THEME
    if "_awakening" in name:
        return AWAKENING_THEME
    return MARINE_THEME


def dp(value: float) -> dict:
    """`value` of the device's dp in canvas dp."""
    return {"op": "/", "args": [value, {"op": "max", "args": [{"state": PHYSICAL}, 0.05]}]}


# The text size a device class starts at (RetainedUI_DeviceTextDefault):
# the canvas needs it, the touch layouts divide it out.
DEVICE_TEXT = {"op": "select", "args": [{"op": "==", "args": [{"state": DEVICE}, "phone"]}, 1.5,
                                        {"op": "select", "args": [{"op": "||", "args": [
                                            {"op": "==", "args": [{"state": DEVICE}, "tablet"]},
                                            {"op": "==", "args": [{"state": DEVICE}, "handheld"]}]}, 1.25, 1]}]}
# A text length on the canvas, which the runtime grows by the text size:
# the factor that leaves the touch documents' size, the player's choice over
# the device's starting size.
TEXT_NORMAL = {"op": "/", "args": [{"op": "max", "args": [1, {"op": "/", "args": [{"state": TEXT}, DEVICE_TEXT]}]},
                                   {"op": "max", "args": [{"state": TEXT}, 0.05]}]}
TEXT_LENGTHS = ("font-size", "line-height")


def declare_sources(result: dict) -> None:
    """The view sources the touch layout reads in a canvas document."""
    states = result.setdefault("state", {})
    states.setdefault(TARGET, {"type": "number", "initial": 0, "view": "target"})
    states.setdefault(PHYSICAL, {"type": "number", "initial": 1, "view": "physical"})
    states.setdefault(TEXT, {"type": "number", "initial": 1, "view": "text"})
    states.setdefault(DEVICE, {"type": "string", "initial": "", "view": "device"})


class Sizes:
    """Lengths in the device's dp: bound to view.physical in a canvas
    document, as authored in a touch document, whose dp is the device's."""

    def __init__(self, bindings: list | None):
        self.bindings = bindings

    def set(self, node: dict, sizes: dict) -> dict:
        for prop, value in sizes.items():
            node["properties"][prop] = length(value)
            if self.bindings is not None:
                bound = dp(value)
                if prop in TEXT_LENGTHS:
                    bound = {"op": "*", "args": [bound, TEXT_NORMAL]}
                self.bindings.append({"id": f"touch.{node['id']}.{prop}", "node": node["id"], "property": prop, "value": bound})
        return node


# ------------------------------------------------------- Quake 4 touch primitives

def _cut_dims(sizes: Sizes, theme: TouchTheme) -> tuple[float, float]:
    """Lower-leading cut dimensions (cut_x, cut_y): 45-degree chamfer on
    Marine/Awakening, 30-degree shoulder on Strogg. Canvas documents scale
    slightly larger in canvas dp so the chamfer stays bold at phone DPI."""
    base = 16.0 if sizes.bindings is not None else 11.0
    if theme.strogg:
        return round(base * 1.55, 2), round(base * 0.9, 2)
    return base, base


def _marker_node(sizes: Sizes, ident: str, theme: TouchTheme, tint: list, *,
                 left: float = 11.0, top: float = 12.0, size: float = 7.0, opacity: float = 1.0) -> dict:
    """An exact physical-dp Quake 4 corner marker (◥ on Marine/Awakening,
    slanted parallelogram on Strogg)."""
    if theme.strogg:
        pts = [({"fraction": 0.27}, 0), ({"fraction": 1}, 0), ({"fraction": 0.73}, {"fraction": 1}), (0, {"fraction": 1})]
    else:
        pts = [(0, 0), ({"fraction": 1}, 0), ({"fraction": 1}, {"fraction": 1})]
    node = vector(ident, {**absolute(left=left, top=top, width=size, height=size), "opacity": number(opacity),
                          "pointer-events": keyword("none")}, [path("mark", pts, fill=solid(tint))])
    return sizes.set(node, {"left": left, "top": top, "width": size, "height": size})


def _chevron_node(sizes: Sizes, ident: str, direction: str, tint: list, *,
                  inset: float = 13.0, size: float = 11.0, opacity: float = 0.85) -> dict:
    """A crisp directional chevron (< for Back, > for navigation categories)."""
    if direction == "left":
        pts = [({"fraction": 0.72}, {"fraction": 0.12}), ({"fraction": 0.24}, {"fraction": 0.5}),
               ({"fraction": 0.72}, {"fraction": 0.88})]
        pos = {**absolute(left=inset, width=size, height=size), "top": length(50, "%"), "margin-top": length(-size / 2)}
        node = vector(ident, {**pos, "opacity": number(opacity), "pointer-events": keyword("none")},
                      [path("chev", pts, closed=False, stroke=stroke(solid(tint), 1.8))])
        return sizes.set(node, {"left": inset, "width": size, "height": size, "margin-top": -size / 2})
    pts = [({"fraction": 0.28}, {"fraction": 0.12}), ({"fraction": 0.76}, {"fraction": 0.5}),
           ({"fraction": 0.28}, {"fraction": 0.88})]
    pos = {**absolute(right=inset, width=size, height=size), "top": length(50, "%"), "margin-top": length(-size / 2)}
    node = vector(ident, {**pos, "opacity": number(opacity), "pointer-events": keyword("none")},
                  [path("chev", pts, closed=False, stroke=stroke(solid(tint), 1.6))])
    return sizes.set(node, {"right": inset, "width": size, "height": size, "margin-top": -size / 2})


def _states(timelines: list, ident: str, theme: TouchTheme, *, has_marker: bool = True, has_hot_chevron: bool = False) -> dict:
    """A touch button's feedback: hover and focus light its directional wash,
    chamfered focus rail, corner marker and label in the family's hot colour."""
    hot_rgb = rgb(theme.hot)
    rest_text = list(theme.text)
    dis_text = list(theme.text_disabled)

    def keys(wash: float, rail: float, mark_rest: float, mark_hot: float, tint: list) -> list:
        entries = [(f"{ident}-wash", "opacity", number(wash)), (f"{ident}-rail", "opacity", number(rail)),
                   (f"{ident}-label", "color", colour(tint))]
        if has_marker:
            entries += [(f"{ident}-marker", "opacity", number(mark_rest)), (f"{ident}-marker-hot", "opacity", number(mark_hot))]
        if has_hot_chevron:
            entries += [(f"{ident}-chev", "opacity", number(mark_rest)), (f"{ident}-chev-hot", "opacity", number(mark_hot))]
        return entries

    looks = {
        "default": keys(0, 0, 0.72, 0, rest_text),
        "hover": keys(0.65, 0.55, 0, 1, hot_rgb),
        "focus": keys(0.85, 1, 0, 1, hot_rgb),
        "pressed": keys(1, 1, 0, 1, hot_rgb),
        "disabled": keys(0, 0, 0.25, 0, dis_text),
    }
    durations = {"default": 180, "hover": 1, "focus": 80, "pressed": 1, "disabled": 150}
    ids = {}
    for state, entries in looks.items():
        timeline = f"{ident}.{state}"
        timelines.append({"id": timeline, "durationMs": durations[state], "tracks": [
            track(node, prop, [(0, value), (durations[state], value)]) for node, prop, value in entries]})
        ids[state] = timeline
    return ids


def button(sizes: Sizes, timelines: list, ident: str, key: str, control: dict, *,
           width=None, theme: TouchTheme = MARINE_THEME, primary: bool = False,
           chevron: str | None = None, font_size: float = LABEL_DP, line_height: float = LINE_DP,
           pad_y: float = PAD_DP, nowrap: bool = False, margin_bottom: float = GAP_DP,
           marker: bool = True) -> dict:
    """An authentic Quake 4 open cut touch plate: lower-leading chamfer,
    opaque-backed directional family wash fading toward the trailing edge,
    open leading+cut+bottom rail (no closed 4-sided box), corner marker and
    chamfer-conforming focus accent."""
    cx, cy = _cut_dims(sizes, theme)
    cut = [(0, 0), ({"fraction": 1}, 0), ({"fraction": 1}, {"fraction": 1}), (cx, {"fraction": 1}), (0, {"fraction": 1, "dp": -cy})]
    open_rail = [(0.9, 0), (0.9, {"fraction": 1, "dp": -cy}), (cx, {"fraction": 1, "dp": -0.9}), ({"fraction": 1}, {"fraction": 1, "dp": -0.9})]
    top_tick = [(0.9, 0.75), ({"fraction": 0.42}, 0.75)]
    wash_a = (0.36, 0.22, 0.05) if primary else (0.22, 0.13, 0.025)
    rail_a = (0.95, 0.75, 0.22) if primary else (0.78, 0.56, 0.14)
    plate_bg = list(theme.plate_bg)
    plate_bg_end = [*plate_bg[:3], round(plate_bg[3] * 0.84, 3)]
    plate = vector(f"{ident}-plate", {**b.FULL, "pointer-events": keyword("none")}, [
        path("base", cut, fill=b.linear((0, 0), ({"fraction": 1}, 0), [(0, plate_bg), (0.75, plate_bg), (1, plate_bg_end)])),
        path("tint", cut, fill=b.linear((0, 0), ({"fraction": 1}, 0), [
            (0, rgb(theme.rail, wash_a[0])), (0.55, rgb(theme.rail, wash_a[1])), (1, rgb(theme.rail, wash_a[2]))])),
        path("top", top_tick, closed=False, stroke=stroke(b.linear((0, 0), ({"fraction": 0.42}, 0), [
            (0, rgb(theme.rail_bright, 0.32 if primary else 0.20)), (1, rgb(theme.rail_bright, 0))]), 1)),
        path("rail", open_rail, closed=False, stroke=stroke(b.linear((0, 0), ({"fraction": 1}, 0), [
            (0, rgb(theme.rail_bright, rail_a[0])), (0.65, rgb(theme.rail_bright, rail_a[1])),
            (1, rgb(theme.rail_bright, rail_a[2]))]), 1.6 if primary else 1.4)),
    ])
    wash = vector(f"{ident}-wash", {**b.FULL, "opacity": number(0), "pointer-events": keyword("none")}, [
        path("wash", cut, fill=b.linear((0, 0), ({"fraction": 1}, 0), [
            (0, rgb(theme.hot, 0.36)), (0.55, rgb(theme.hot, 0.16)), (1, rgb(theme.hot, 0.02))]))])
    # Focus accent follows the exact chamfered leading + cut + bottom contour.
    rail = vector(f"{ident}-rail", {**b.FULL, "opacity": number(0), "pointer-events": keyword("none")}, [
        path("inset", [(2.2, 1.5), (2.2, {"fraction": 1, "dp": -cy - 0.5}), (cx + 0.5, {"fraction": 1, "dp": -2.2}),
                       ({"fraction": 0.88}, {"fraction": 1, "dp": -2.2})], closed=False,
             stroke=stroke(b.linear((0, 0), ({"fraction": 0.88}, 0), [
                 (0, rgb(theme.hot, 1.0)), (0.72, rgb(theme.hot, 0.85)), (1, rgb(theme.hot, 0))]), 2.0))])
    children = [plate, wash, rail]
    has_marker = marker and chevron != "left"
    if has_marker:
        children.append(_marker_node(sizes, f"{ident}-marker", theme, rgb(theme.marker), left=11.0, top=12.0, size=7.0, opacity=0.72))
        children.append(_marker_node(sizes, f"{ident}-marker-hot", theme, rgb(theme.hot), left=11.0, top=12.0, size=7.0, opacity=0.0))
    has_hot_chevron = chevron in ("left", "right")
    if has_hot_chevron:
        chev_inset = 10.0 if chevron == "left" else 13.0
        children.append(_chevron_node(sizes, f"{ident}-chev", chevron, rgb(theme.rail_bright), inset=chev_inset, opacity=0.72))
        children.append(_chevron_node(sizes, f"{ident}-chev-hot", chevron, rgb(theme.hot), inset=chev_inset, opacity=0.0))
    pad_left = 26.0 if chevron == "left" else 26.0
    pad_right = 30.0 if chevron == "right" else 14.0
    text = label(f"{ident}-label", key, {"position": keyword("relative"), "display": keyword("block"), "font-family": font(theme.face),
                 "color": colour(list(theme.text)), "white-space": keyword("nowrap" if nowrap else "normal"),
                 **({"overflow": keyword("hidden"), "text-overflow": keyword("ellipsis")} if nowrap else {}),
                 "pointer-events": keyword("none")})
    sizes.set(text, {"font-size": font_size, "line-height": line_height, "padding-top": pad_y, "padding-bottom": pad_y,
                     "padding-left": pad_left, "padding-right": pad_right})
    children.append(text)
    box_props = {"position": keyword("relative"), "display": keyword("block"), "opacity": number(1), "flex-shrink": number(0),
                 "box-sizing": keyword("border-box"), "max-width": length(100, "%")}
    if width is None:
        box_props["width"] = length(100, "%")
    elif width == "auto":
        box_props["width"] = keyword("auto")
    node = group(ident, box_props, children, control={"role": "button", "label": key, **control,
                 "states": _states(timelines, ident, theme, has_marker=has_marker, has_hot_chevron=has_hot_chevron)})
    extra_sizes = {}
    if margin_bottom:
        extra_sizes["margin-bottom"] = margin_bottom
    else:
        node["properties"]["margin-bottom"] = length(0)
    if isinstance(width, (int, float)):
        extra_sizes["width"] = width
    if extra_sizes:
        sizes.set(node, extra_sizes)
    return node


def heading(sizes: Sizes, ident: str, key: str, *, theme: TouchTheme = MARINE_THEME, size: float = TITLE_DP) -> dict:
    """A Quake 4 section or screen title with corner marker and trailing rule."""
    text = label(f"{ident}-text", key, {"position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
                                        "font-family": font(theme.face), "color": colour(list(theme.text)),
                                        "white-space": keyword("normal"), "pointer-events": keyword("none")})
    sizes.set(text, {"font-size": size, "line-height": round(size * 1.35, 1), "padding-left": 18, "padding-bottom": 6})
    mark = _marker_node(sizes, f"{ident}-mark", theme, rgb(theme.marker), left=2.0, top=round(size * 0.28, 1), size=7.0, opacity=0.85)
    rule = vector(f"{ident}-rule", {**absolute(left=0, bottom=0, right=0, height=1.5), "pointer-events": keyword("none")}, [
        path("rule", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(b.linear((0, 0), ({"fraction": 1}, 0), [
            (0, rgb(theme.rail_bright, 0.65)), (0.55, rgb(theme.rail, 0.35)), (1, rgb(theme.rail, 0))]), 1.2))])
    node = group(ident, {"position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
                         "pointer-events": keyword("none"), "flex-shrink": number(0)}, [mark, text, rule])
    return sizes.set(node, {"margin-top": 8, "margin-bottom": 12})


def touch_card_frame(ident: str, theme: TouchTheme, sizes: Sizes, *, header_h: float | None = None) -> dict:
    """An authentic Section 6 asymmetric chamfered card frame: 12 dp major cuts
    at top-trailing and bottom-leading, 3 dp minor cuts at the other two, black
    outer rim, opaque card body and family rail (plus optional header wash)."""
    major = 16.0 if sizes.bindings is not None else 12.0
    minor = 4.0 if sizes.bindings is not None else 3.0
    edge = 0.75
    outline = [
        (minor, edge), ({"fraction": 1, "dp": -major}, edge), ({"fraction": 1, "dp": -edge}, major),
        ({"fraction": 1, "dp": -edge}, {"fraction": 1, "dp": -minor}), ({"fraction": 1, "dp": -minor}, {"fraction": 1, "dp": -edge}),
        (major, {"fraction": 1, "dp": -edge}), (edge, {"fraction": 1, "dp": -major}), (edge, minor),
    ]
    paths = [
        path("rim", outline, stroke=stroke(solid([0, 0, 0, 1]), 4)),
        path("body", outline, fill=solid(list(theme.card_bg))),
    ]
    if header_h is not None:
        h = header_h * (1.6 if sizes.bindings is not None else 1.0)
        paths += [
            path("wash", [(minor, edge), ({"fraction": 1, "dp": -major}, edge), ({"fraction": 1, "dp": -edge}, major),
                          ({"fraction": 1, "dp": -edge}, h), (edge, h), (edge, minor)],
                 fill=b.linear((0, 0), (0, h), [
                     (0, rgb(theme.rail, 0.22)), (0.65, rgb(theme.rail, 0.08)), (1, rgb(theme.rail, 0.0))])),
        ]
    paths += [
        path("rail", outline, stroke=stroke(solid(rgb(theme.rail_card, 0.90)), 1.5)),
        path("accent", [({"fraction": 1, "dp": -major - 6}, edge), ({"fraction": 1, "dp": -edge}, major + 6)],
             closed=False, stroke=stroke(solid(rgb(theme.rail_bright, 0.45)), 1.0)),
    ]
    return vector(ident, {**b.FULL, "pointer-events": keyword("none")}, paths)


def touch_backdrop(ident: str, theme: TouchTheme) -> dict:
    """Atmospheric vertical gradient backdrop in the active family's dark tones."""
    return vector(ident, {**b.FULL, "pointer-events": keyword("none")}, [
        path("fill", [(0, 0), ({"fraction": 1}, 0), ({"fraction": 1}, {"fraction": 1}), (0, {"fraction": 1})],
             fill=b.linear((0, 0), (0, {"fraction": 1}), [(0, list(theme.backdrop_top)), (1, list(theme.backdrop_bottom))]))])


# --------------------------------------------------------------- menu levels

def _find(node: dict, ident: str):
    return next((item for item in walk_nodes(node) if item["id"] == ident), None)


def _binding(result: dict, node: str, prop: str):
    return next((entry for entry in result.get("bindings", []) if entry["node"] == node and entry["property"] == prop), None)


def hide_in_touch(result: dict, ident: str) -> None:
    """The node gives way to the touch column there; elsewhere it is as it was."""
    node = _find(result["root"], ident)
    if node is None:
        raise SystemExit(f"{result['id']}: no node {ident} to set aside in the touch variant")
    existing = _binding(result, ident, "display")
    if existing is not None:
        existing["value"] = {"op": "select", "args": [TOUCH, "none", existing["value"]]}
        return
    shown = node["properties"].setdefault("display", keyword("block"))["value"]
    result.setdefault("bindings", []).append({"id": f"touch.{ident}.display", "node": ident, "property": "display",
                                              "value": {"op": "select", "args": [TOUCH, "none", shown]}})


def twin(result: dict, sizes: Sizes, source: str, *, theme: TouchTheme = MARINE_THEME,
         primary: bool = False, chevron: str | None = None) -> dict:
    """A touch button doing what the composition's control `source` does,
    shown and enabled when it is."""
    found = _find(result["root"], source)
    if found is None or "control" not in found:
        raise SystemExit(f"{result['id']}: no control {source} for the touch column")
    control = found["control"]
    ident = f"touch-{source}"
    node = button(sizes, result.setdefault("timelines", []), ident, control["label"],
                  {key: control[key] for key in ("action", "event") if key in control},
                  theme=theme, primary=primary, chevron=chevron)
    for prop in ("display", "enabled"):
        bound = _binding(result, source, prop)
        if bound is not None:
            result["bindings"].append({"id": f"touch.{ident}.{prop}", "node": ident, "property": prop, "value": bound["value"]})
    # A choice among buttons (a difficulty or campaign) lights the chosen one:
    # the twin outlines itself in the family's hot colour while its source's lit art shows.
    lit = next((bound for name in (f"{source}-lit", f"{source}-plate-lit") if (bound := _binding(result, name, "display"))), None)
    if lit is not None:
        cx, cy = _cut_dims(sizes, theme)
        cut = [(0, 0), ({"fraction": 1}, 0), ({"fraction": 1}, {"fraction": 1}), (cx, {"fraction": 1}), (0, {"fraction": 1, "dp": -cy})]
        mark = vector(f"{ident}-chosen", {**b.FULL, "display": keyword("none"), "pointer-events": keyword("none")}, [
            path("fill", cut, fill=b.linear((0, 0), ({"fraction": 1}, 0), [
                (0, rgb(theme.hot, 0.24)), (0.65, rgb(theme.hot, 0.08)), (1, rgb(theme.hot, 0))])),
            path("chosen", cut, stroke=stroke(solid(rgb(theme.hot)), 2.2))])
        node["children"].insert(1, mark)
        result["bindings"].append({"id": f"touch.{ident}-chosen.display", "node": mark["id"], "property": "display",
                                   "value": lit["value"]})
    return node


def _follow_twins(steps: list, twins: set) -> None:
    """Each step that focuses a control the touch column twins focuses the
    twin instead in the touch variant, where the control is set aside."""
    for index, step in enumerate(steps):
        if not isinstance(step, dict):
            continue
        if step.get("op") == "focus" and step.get("control") in twins:
            steps[index] = {"op": "if", "condition": TOUCH, "then": [{"op": "focus", "control": f"touch-{step['control']}"}],
                            "else": [step]}
            continue
        for branch in ("then", "else"):
            if isinstance(step.get(branch), list):
                _follow_twins(step[branch], twins)


def _mirror_depart_opacity(result: dict) -> None:
    """Mirror every timeline track animating 'home' or 'content' opacity onto
    the 'touch' layer so parent touch menus fade out cleanly on sub-page
    handoffs (depart, subpageEnter*, detailEnter*, rest) instead of bleeding
    through underneath child screens."""
    for timeline in result.get("timelines", []):
        tracks = timeline.get("tracks", [])
        if any(t.get("node") == "touch" and t.get("property") == "opacity" for t in tracks):
            continue
        source_track = next((t for t in tracks if t.get("property") == "opacity" and t.get("node") in ("home", "content")), None)
        if source_track is not None:
            cloned = copy.deepcopy(source_track)
            cloned["node"] = "touch"
            tracks.append(cloned)


def _wordmark(sizes: Sizes, ident: str = "touch-wordmark") -> dict:
    """The Quake 4 additive wordmark, sized cleanly for mobile columns."""
    pic = picture(f"{ident}-img", "gfx/guis/mainmenu/q4text", {
        "position": keyword("relative"), "display": keyword("block"), "max-width": length(100, "%"),
        "margin-left": keyword("auto"), "margin-right": keyword("auto"),
        "image-blend": keyword("additive"), "image-color": colour([1, 1, 1, 1]), "pointer-events": keyword("none")}, fit="contain")
    sizes.set(pic, {"width": 270, "height": 66})
    wrap = group(ident, {"position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
                         "pointer-events": keyword("none"), "flex-shrink": number(0)}, [pic])
    return sizes.set(wrap, {"margin-top": 4, "margin-bottom": 12})


def _info_card(sizes: Sizes, ident: str, theme: TouchTheme, children: list, *, display: str = "block") -> dict:
    """A compact Section 6 context card inside a touch menu column."""
    frame = touch_card_frame(f"{ident}-frame", theme, sizes)
    card = group(ident, {"position": keyword("relative"), "display": keyword(display), "width": length(100, "%"),
                         "box-sizing": keyword("border-box"), "flex-shrink": number(0), "pointer-events": keyword("none")},
                 [frame, *children])
    return sizes.set(card, {"padding-left": 14, "padding-right": 14, "padding-top": 12, "padding-bottom": 12, "margin-bottom": 12})


def _continue_card(result: dict, sizes: Sizes, theme: TouchTheme) -> dict:
    """Compact save preview card shown above CONTINUE when a save exists."""
    bindings = result.setdefault("bindings", [])
    shot = picture("touch-continue-shot", "", {"position": keyword("relative"), "display": keyword("block"), "flex-shrink": number(0)})
    sizes.set(shot, {"width": 84, "height": 63, "margin-right": 12})
    bindings.append({"id": "touch.continue-shot.image", "node": "touch-continue-shot", "property": "image",
                     "value": {"state": "menu_continue_shot"}})
    title = label("touch-continue-title", "#str_200984", {"position": keyword("relative"), "display": keyword("block"),
                  "font-family": font("lowpixel"), "color": colour([1, 1, 1, 0.94]), "white-space": keyword("normal")})
    sizes.set(title, {"font-size": 15, "line-height": 19, "margin-bottom": 3})
    bindings.append({"id": "touch.continue-title.text", "node": "touch-continue-title", "property": "text",
                     "value": {"state": "menu_continue_title"}})
    detail = label("touch-continue-detail", "#str_230030", {"position": keyword("relative"), "display": keyword("block"),
                   "font-family": font("lowpixel"), "color": colour(list(theme.text_dim)), "white-space": keyword("normal")})
    sizes.set(detail, {"font-size": 13, "line-height": 17})
    bindings.append({"id": "touch.continue-detail.text", "node": "touch-continue-detail", "property": "text",
                     "value": {"state": "menu_continue_detail"}})
    meta = group("touch-continue-meta", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("column"),
                                         "justify-content": keyword("center"), "flex-grow": number(1), "flex-shrink": number(1),
                                         "min-width": length(0)}, [title, detail])
    row = group("touch-continue-row", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                       "align-items": keyword("center"), "width": length(100, "%")}, [shot, meta])
    card = _info_card(sizes, "touch-continue-card", theme, [row], display="none")
    bindings.append({"id": "touch.continue-card.display", "node": "touch-continue-card", "property": "display",
                     "value": {"op": "select", "args": [{"state": "menu_continue"}, "block", "none"]}})
    return card


def _pause_context_card(result: dict, sizes: Sizes, theme: TouchTheme) -> list:
    """Mission context card for SP pause menus (Marine, Strogg, Awakening)."""
    bindings = result.setdefault("bindings", [])
    parts = [heading(sizes, "touch-title", "#str_230031", theme=theme)]
    shot = picture("touch-pause-shot", "", {"position": keyword("relative"), "display": keyword("block"), "flex-shrink": number(0)})
    sizes.set(shot, {"width": 92, "height": 69, "margin-right": 12})
    bindings.append({"id": "touch.pause-shot.image", "node": "touch-pause-shot", "property": "image",
                     "value": {"state": "pause_shot"}})
    lvl = label("touch-pause-level", "#str_230030", {"position": keyword("relative"), "display": keyword("block"),
                "font-family": font(theme.face), "color": colour(list(theme.text)), "white-space": keyword("normal")})
    sizes.set(lvl, {"font-size": 16, "line-height": 20, "margin-bottom": 3})
    bindings.append({"id": "touch.pause-level.text", "node": "touch-pause-level", "property": "text",
                     "value": {"state": "pause_level"}})
    det = label("touch-pause-detail", "#str_230030", {"position": keyword("relative"), "display": keyword("block"),
                "font-family": font("lowpixel"), "color": colour(list(theme.text_dim)), "white-space": keyword("normal")})
    sizes.set(det, {"font-size": 14, "line-height": 18, "margin-bottom": 2})
    bindings.append({"id": "touch.pause-detail.text", "node": "touch-pause-detail", "property": "text",
                     "value": {"state": "pause_detail"}})
    saved = label("touch-pause-saved", "#str_230030", {"position": keyword("relative"), "display": keyword("block"),
                  "font-family": font("lowpixel"), "color": colour(rgb(theme.value, 0.85)), "white-space": keyword("normal")})
    sizes.set(saved, {"font-size": 12, "line-height": 16})
    bindings.append({"id": "touch.pause-saved.text", "node": "touch-pause-saved", "property": "text",
                     "value": {"state": "pause_saved"}})
    meta = group("touch-pause-meta", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("column"),
                                      "justify-content": keyword("center"), "flex-grow": number(1), "flex-shrink": number(1),
                                      "min-width": length(0)}, [lvl, det, saved])
    row = group("touch-pause-row", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                    "align-items": keyword("center"), "width": length(100, "%")}, [shot, meta])
    parts.append(_info_card(sizes, "touch-pause-card", theme, [row]))
    return parts


def _arena_pause_context_card(result: dict, sizes: Sizes, theme: TouchTheme) -> list:
    """Match status card for Arena pause menu."""
    bindings = result.setdefault("bindings", [])
    parts = [heading(sizes, "touch-title", "#str_42186", theme=theme)]
    shot = picture("touch-arena-shot", "", {"position": keyword("relative"), "display": keyword("block"), "flex-shrink": number(0)})
    sizes.set(shot, {"width": 92, "height": 69, "margin-right": 12})
    bindings.append({"id": "touch.arena-shot.image", "node": "touch-arena-shot", "property": "image",
                     "value": {"state": "pause_shot"}})
    name = label("touch-arena-title", "#str_42006", {"position": keyword("relative"), "display": keyword("block"),
                 "font-family": font(theme.face), "color": colour(list(theme.text)), "white-space": keyword("normal")})
    sizes.set(name, {"font-size": 16, "line-height": 20, "margin-bottom": 2})
    bindings.append({"id": "touch.arena-title.text", "node": "touch-arena-title", "property": "text",
                     "value": {"state": "arena_pause_title"}})
    mode = label("touch-arena-mode", "#str_42006", {"position": keyword("relative"), "display": keyword("block"),
                 "font-family": font("lowpixel"), "color": colour(list(theme.text_dim)), "white-space": keyword("normal")})
    sizes.set(mode, {"font-size": 14, "line-height": 18})
    bindings.append({"id": "touch.arena-mode.text", "node": "touch-arena-mode", "property": "text",
                     "value": {"state": "arena_pause_mode"}})
    score = label("touch-arena-score", "#str_42006", {"position": keyword("relative"), "display": keyword("block"),
                  "font-family": font("lowpixel"), "color": colour(rgb(theme.value)), "white-space": keyword("normal")})
    sizes.set(score, {"font-size": 14, "line-height": 18, "margin-top": 2})
    bindings.append({"id": "touch.arena-score.text", "node": "touch-arena-score", "property": "text",
                     "value": {"state": "arena_pause_score"}})
    meta = group("touch-arena-meta", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("column"),
                                      "justify-content": keyword("center"), "flex-grow": number(1), "flex-shrink": number(1),
                                      "min-width": length(0)}, [name, mode, score])
    row = group("touch-arena-row", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                    "align-items": keyword("center"), "width": length(100, "%")}, [shot, meta])
    parts.append(_info_card(sizes, "touch-arena-card", theme, [row]))
    return parts


def _description_card(result: dict, sizes: Sizes, theme: TouchTheme, ident: str, text_expr, initial_key: str) -> dict:
    """Live description card (e.g. selected difficulty description)."""
    text = label(f"{ident}-text", initial_key, {"position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
                 "font-family": font("lowpixel"), "color": colour(list(theme.text_dim)), "white-space": keyword("normal")})
    sizes.set(text, {"font-size": 15, "line-height": 20})
    result.setdefault("bindings", []).append({"id": f"touch.{ident}-text.text", "node": f"{ident}-text", "property": "text", "value": text_expr})
    return _info_card(sizes, ident, theme, [text])


def _touch_objectives_overlay(result: dict, theme: TouchTheme) -> None:
    """Touch-native Objectives view inside pause*'s objectives modal."""
    content = _find(result["root"], "objectives-content")
    canvas = _find(result["root"], "objectives-canvas")
    if content is None or canvas is None:
        return
    hide_in_touch(result, "objectives-canvas")
    bindings = result.setdefault("bindings", [])
    timelines = result.setdefault("timelines", [])
    sizes = Sizes(bindings)
    back = button(sizes, timelines, "touch-objectives-back", "#str_230045", {"event": "objectivesHide"},
                  width="auto", theme=theme, chevron="left", font_size=14, line_height=20, pad_y=12, nowrap=True, margin_bottom=0)
    sizes.set(back, {"margin-right": 12, "min-width": 100})
    title = label("touch-objectives-title", "#str_200380", {"position": keyword("relative"), "display": keyword("block"),
                  "flex-grow": number(1), "flex-shrink": number(1), "min-width": length(0),
                  "font-family": font(theme.face), "color": colour(list(theme.text)), "white-space": keyword("nowrap"),
                  "overflow": keyword("hidden"), "text-overflow": keyword("ellipsis"), "pointer-events": keyword("none")})
    sizes.set(title, {"font-size": 18, "line-height": 24})
    rule = vector("touch-objectives-hrule", {**absolute(left=0, bottom=0, right=0, height=1.5), "pointer-events": keyword("none")}, [
        path("rule", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.7)), 1.5))])
    header = group("touch-objectives-header", {"position": keyword("relative"), "display": keyword("flex"),
                   "flex-direction": keyword("row"), "align-items": keyword("center"), "width": length(100, "%"),
                   "box-sizing": keyword("border-box"), "flex-shrink": number(0),
                   "background-color": colour(list(theme.header_bg))}, [rule, back, title])
    sizes.set(header, {"min-height": HEADER_DP, "padding-left": 8, "padding-right": 12, "padding-top": 4, "padding-bottom": 4})

    cards = []
    for index in range(b.OBJECTIVE_PAGE_ROWS):
        oid = f"touch-obj-{index}"
        otitle = label(f"{oid}-title", "#str_230030", {"position": keyword("relative"), "display": keyword("block"),
                       "width": length(100, "%"), "font-family": font(theme.face), "color": colour(list(theme.text)),
                       "white-space": keyword("normal")})
        sizes.set(otitle, {"font-size": 15, "line-height": 20, "margin-bottom": 6})
        bindings.append({"id": f"touch.{oid}-title.text", "node": f"{oid}-title", "property": "text",
                         "value": {"state": f"pause_objective_{index}"}})
        oshot = picture(f"{oid}-shot", "", {"position": keyword("relative"), "display": keyword("block"), "flex-shrink": number(0)})
        sizes.set(oshot, {"width": 96, "height": 72, "margin-right": 12})
        bindings.append({"id": f"touch.{oid}-shot.image", "node": f"{oid}-shot", "property": "image",
                         "value": {"state": f"pause_objective_shot_{index}"}})
        odesc = label(f"{oid}-text", "#str_230030", {"position": keyword("relative"), "display": keyword("block"),
                      "flex-grow": number(1), "flex-shrink": number(1), "min-width": length(0),
                      "font-family": font("lowpixel"), "color": colour(list(theme.text_dim)), "white-space": keyword("normal")})
        sizes.set(odesc, {"font-size": 14, "line-height": 19})
        bindings.append({"id": f"touch.{oid}-text.text", "node": f"{oid}-text", "property": "text",
                         "value": {"state": f"pause_objective_text_{index}"}})
        body = group(f"{oid}-body", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                     "align-items": keyword("flex-start"), "width": length(100, "%")}, [oshot, odesc])
        card = _info_card(sizes, oid, theme, [otitle, body], display="none")
        bindings.append({"id": f"touch.{oid}.display", "node": oid, "property": "display",
                         "value": {"op": "select", "args": [{"op": ">", "args": [{"state": "pause_objective_count"}, index]}, "block", "none"]}})
        cards.append(card)

    empty_text = label("touch-obj-empty-text", "#str_200935", {"position": keyword("relative"), "display": keyword("block"),
                       "width": length(100, "%"), "font-family": font("lowpixel"), "color": colour(list(theme.text_dim)),
                       "white-space": keyword("normal")})
    sizes.set(empty_text, {"font-size": 15, "line-height": 20})
    empty_card = _info_card(sizes, "touch-obj-empty", theme, [empty_text], display="none")
    bindings.append({"id": "touch.obj-empty.display", "node": "touch-obj-empty", "property": "display",
                     "value": {"op": "select", "args": [{"op": "==", "args": [{"state": "pause_objective_count"}, 0]}, "block", "none"]}})

    done_head = heading(sizes, "touch-obj-done-head", "#str_230047", theme=theme, size=15)
    done_items = [done_head]
    for index in range(b.COMPLETED_ROWS):
        did = f"touch-obj-done-{index}"
        dtext = label(f"{did}-text", "#str_230030", {"position": keyword("relative"), "display": keyword("block"),
                      "width": length(100, "%"), "font-family": font("lowpixel"), "color": colour([1, 1, 1, 0.52]),
                      "white-space": keyword("normal")})
        sizes.set(dtext, {"font-size": 14, "line-height": 19, "padding-left": 18})
        bindings.append({"id": f"touch.{did}-text.text", "node": f"{did}-text", "property": "text",
                         "value": {"state": f"pause_completed_{index}"}})
        check = vector(f"{did}-check", {**absolute(left=0, top=4, width=11, height=10), "pointer-events": keyword("none")}, [
            path("check", [({"fraction": 0.08}, {"fraction": 0.55}), ({"fraction": 0.36}, {"fraction": 0.85}),
                           ({"fraction": 0.92}, {"fraction": 0.15})], closed=False,
                 stroke=stroke(solid(rgb(theme.hot if theme.strogg else "#B5C784", 0.65)), 1.8))])
        sizes.set(check, {"top": 4, "width": 11, "height": 10})
        row = group(did, {"position": keyword("relative"), "display": keyword("none"), "width": length(100, "%")}, [check, dtext])
        sizes.set(row, {"margin-bottom": 6})
        bindings.append({"id": f"touch.{did}.display", "node": did, "property": "display",
                         "value": {"op": "select", "args": [{"op": ">", "args": [{"state": "pause_completed_count"}, index]}, "block", "none"]}})
        done_items.append(row)
    done_group = group("touch-obj-done", {"position": keyword("relative"), "display": keyword("none"), "width": length(100, "%")}, done_items)
    bindings.append({"id": "touch.obj-done.display", "node": "touch-obj-done", "property": "display",
                     "value": {"op": "select", "args": [{"op": ">", "args": [{"state": "pause_completed_count"}, 0]}, "block", "none"]}})

    col = sizes.set(group("touch-objectives-col", {"position": keyword("relative"), "display": keyword("block"),
                          "max-width": length(100, "%"), "margin-left": keyword("auto"), "margin-right": keyword("auto")},
                          [*cards, empty_card, done_group]), {"width": COLUMN_DP})
    scroll = sizes.set(group("touch-objectives-scroll", {"position": keyword("relative"), "display": keyword("block"),
                             "width": length(100, "%"), "flex-grow": number(1), "flex-shrink": number(1), "min-height": length(0),
                             "overflow": keyword("auto"), "box-sizing": keyword("border-box")}, [col]),
                       {"padding-left": MARGIN_DP, "padding-right": MARGIN_DP, "padding-top": 14, "padding-bottom": 20})
    layer = group("touch-objectives", {**b.FULL, "display": keyword("none"), "flex-direction": keyword("column"),
                  "background-color": colour([*theme.backdrop_bottom[:3], 0.94])}, [header, scroll])
    bindings.append({"id": "touch.objectives.display", "node": "touch-objectives", "property": "display",
                     "value": {"op": "select", "args": [TOUCH, "flex", "none"]}})
    content["children"].append(layer)
    # Focus the touch Back button when opening objectives in touch mode.
    show_ev = result.get("events", {}).get("objectivesShow")
    if show_ev is not None:
        show_ev.append({"op": "if", "condition": TOUCH, "then": [{"op": "focus", "control": "touch-objectives-back"}]})


def touch_menu(result: dict, title_key: str | None, sources: list, composition: list, *,
               name: str = "", theme: TouchTheme | None = None) -> dict:
    """`result` with its `composition` set aside in the touch variant and
    the touch column of `sources`' twins in its place, under its dialogs and
    notices."""
    theme = theme or theme_for(name or result.get("id", ""))
    declare_sources(result)
    bindings = result.setdefault("bindings", [])
    sizes = Sizes(bindings)
    for ident in composition:
        hide_in_touch(result, ident)

    primary_set = PRIMARY_BUTTONS.get(name, set())
    hub_set = HUB_CHEVRONS.get(name, set())
    back_set = {"back", "restart_back"}

    parts = []
    # Rich identity / context header per menu level.
    if name == "title":
        parts.append(_wordmark(sizes))
        parts.append(_continue_card(result, sizes, theme))
    elif name in ("pause", "pause_strogg", "pause_awakening"):
        parts.extend(_pause_context_card(result, sizes, theme))
    elif name == "arena_pause":
        parts.extend(_arena_pause_context_card(result, sizes, theme))
    elif name == "restartmenu":
        parts.append(_wordmark(sizes))
    elif name == "skill":
        parts.append(heading(sizes, "touch-title", "#str_42009", theme=theme))
        parts.append(_description_card(result, sizes, theme, "touch-skill-desc", {"state": "skill_description"}, "#str_200019"))
    elif name in ("restartlevel", "restartlevel_strogg", "restartlevel_awakening"):
        from retained_difficulty import DIFFICULTIES
        parts.append(heading(sizes, "touch-title", "#str_229983", theme=theme))
        expr = DIFFICULTIES[0][1]
        for idx in range(1, len(DIFFICULTIES)):
            expr = {"op": "select", "args": [{"op": "==", "args": [{"state": "restart.skill"}, idx]}, DIFFICULTIES[idx][1], expr]}
        parts.append(_description_card(result, sizes, theme, "touch-restart-desc", expr, DIFFICULTIES[1][1]))
    elif title_key:
        parts.append(heading(sizes, "touch-title", title_key, theme=theme))

    for source in sources:
        chev = "left" if source in back_set else ("right" if source in hub_set else None)
        parts.append(twin(result, sizes, source, theme=theme, primary=source in primary_set, chevron=chev))

    for steps in result.get("events", {}).values():
        _follow_twins(steps, set(sources))

    inner = sizes.set(group("touch-column", {"position": keyword("relative"), "display": keyword("block"), "max-width": length(100, "%"),
                                             "margin-left": keyword("auto"), "margin-right": keyword("auto")}, parts),
                      {"width": COLUMN_DP})
    scroll = sizes.set(group("touch-scroll", {**absolute(left=0, top=0), "width": length(100, "%"), "height": length(100, "%"),
                                              "overflow": keyword("auto"), "box-sizing": keyword("border-box")}, [inner]),
                       {"padding-left": MARGIN_DP, "padding-right": MARGIN_DP, "padding-top": 20, "padding-bottom": 24})
    layer_children = []
    if result["id"] in SOLID:
        layer_children.append(touch_backdrop("touch-solid-bg", theme))
    elif name == "title":
        # Atmospheric dark scrim so the live montage shines through while labels pop.
        layer_children.append(vector("touch-title-scrim", {**b.FULL, "pointer-events": keyword("none")}, [
            path("scrim", [(0, 0), ({"fraction": 1}, 0), ({"fraction": 1}, {"fraction": 1}), (0, {"fraction": 1})],
                 fill=b.linear((0, 0), (0, {"fraction": 1}), [
                     (0, [0, 0, 0, 0.52]), (0.45, [0, 0, 0, 0.36]), (1, [0, 0, 0, 0.68])]))]))
    layer_children.append(scroll)
    layer = group("touch", {**b.FULL, "display": keyword("none"), "opacity": number(1)}, layer_children)

    shown_cond = TOUCH
    if name in ("pause", "pause_strogg", "pause_awakening"):
        shown_cond = {"op": "&&", "args": [TOUCH, {"op": "!", "args": [{"state": "objectives.visible"}]}]}
    elif name == "multiplayer":
        shown_cond = {"op": "&&", "args": [TOUCH, {"op": "!", "args": [{"state": "setup.open"}]}]}
    bindings.append({"id": "touch.display", "node": "touch", "property": "display",
                     "value": {"op": "select", "args": [shown_cond, "block", "none"]}})

    # Mirror parent 'home'/'content' opacity transitions onto 'touch' so parent
    # touch buttons never bleed through behind departing child pages.
    _mirror_depart_opacity(result)

    # Touch-native Objectives overlay inside pause*.
    if name in ("pause", "pause_strogg", "pause_awakening"):
        _touch_objectives_overlay(result, theme)

    # Under the first dialog of the container that holds one, else under the notices.
    for holder in walk_nodes(result["root"]):
        children = holder.get("children", [])
        at = next((index for index, child in enumerate(children) if "modal" in child), None)
        if at is not None:
            children.insert(at, layer)
            return result
    children = result["root"]["children"]
    at = next((index for index, child in enumerate(children) if child["id"].startswith("notice-")), len(children))
    children.insert(at, layer)
    return result


# Primary CTA buttons per menu level (highlighted with stronger wash/rail).
PRIMARY_BUTTONS = {
    "title": {"nav_continue"},
    "pause": {"nav_resume"}, "pause_strogg": {"nav_resume"}, "pause_awakening": {"nav_resume"},
    "arena_pause": {"nav_resume"},
    "skill": {"start"},
    "campaigns": {"newgame"},
    "restartmenu": {"death_restart"},
    "restartlevel": {"restart_go"}, "restartlevel_strogg": {"restart_go"}, "restartlevel_awakening": {"restart_go"},
}
# Hub buttons that open a sub-screen (get a subtle trailing '>' chevron).
HUB_CHEVRONS = {
    "title": {"nav_singleplayer", "nav_loadgame", "nav_multiplayer", "nav_settings", "link_mods"},
    "singleplayer": {"campaign", "arena"},
    "campaigns": {"newgame", "chapters"},
    "multiplayer": {"join", "create", "demos", "setup", "preferences"},
    "settings": {"controls", "game", "display", "audio"},
    "settings_awakening": {"controls", "game", "display", "audio"},
    "pause": {"nav_savegame", "nav_loadgame", "nav_restart", "nav_objectives", "nav_settings"},
    "pause_strogg": {"nav_savegame", "nav_loadgame", "nav_restart", "nav_objectives", "nav_settings"},
    "pause_awakening": {"nav_savegame", "nav_loadgame", "nav_restart", "nav_objectives", "nav_settings"},
    "arena_pause": {"nav_settings"},
}

# Each menu level's column: its title, the controls it twins in reading
# order, and the composition it sets aside.
PAUSE = (None, ["nav_resume", "nav_savegame", "nav_loadgame", "nav_restart", "nav_objectives", "nav_settings", "nav_quit",
                "link_vrsetup", "link_exit"], ["home", "prompts", "carry", "objectives-bar"])
HUB = ["content", "titles", "prompts"]
MENUS = {
    "title": (None, ["nav_continue", "nav_singleplayer", "nav_loadgame", "nav_multiplayer", "nav_settings", "link_mods",
                     "link_updates", "link_credits", "link_exit"], ["home", "home-stage", "prompts", "carry", "depth-frame"]),
    "pause": PAUSE, "pause_strogg": PAUSE, "pause_awakening": PAUSE,
    "singleplayer": ("#str_42000", ["campaign", "arena", "back"], HUB),
    "campaigns": ("#str_230038", ["quake4", "awakening", "newgame", "chapters", "back"], HUB),
    "multiplayer": ("#str_200002", ["join", "create", "demos", "setup", "preferences", "back"], HUB),
    "settings": ("#str_200009", ["controls", "game", "display", "audio", "defaults", "back"], HUB),
    "settings_awakening": ("#str_200009", ["controls", "game", "display", "audio", "defaults", "back"], HUB),
    "skill": (None, ["skill0", "skill1", "skill2", "skill3", "skill4", "turbo", "start", "back"], HUB),
    "restartmenu": (None, ["death_restart", "death_load", "death_menu", "death_exit"], ["death-stage"]),
    **{name: (None, ["skill-0", "skill-1", "skill-2", "skill-3", "skill-4", "restart_go", "restart_back"], ["restart-stage"])
       for name in ("restartlevel", "restartlevel_strogg", "restartlevel_awakening")},
    "arena_pause": (None, ["nav_resume", "nav_restart", "nav_settings", "nav_leave"], ["home", "prompts"]),
}
# Screens that open over another menu (Restart Level over the pause), whose
# column stands on opaque family backdrop rather than on that menu.
SOLID = ("openq4.restartlevel", "openq4.restartlevel_strogg", "openq4.restartlevel_awakening")


def with_touch_menus(documents: dict) -> None:
    for name, (title_key, sources, composition) in MENUS.items():
        if name in documents:
            theme = theme_for(name)
            documents[name] = touch_dialogs(touch_menu(documents[name], title_key, sources, composition, name=name, theme=theme),
                                            theme=theme)


# ------------------------------------------------------------------ dialogs

def _text_twin(result: dict, sizes: Sizes, source: dict, ident: str, face: str, size: float, line: float, tint: list,
               *, margin_bottom: float = 14) -> dict:
    """A label saying what `source` says (its key, or what its binding says)
    at `size` device dp, wrapping."""
    node = label(ident, source["properties"].get("text", {}).get("value", "#str_230030"), {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"), "font-family": font(face),
        "color": colour(tint), "white-space": keyword("normal"), "pointer-events": keyword("none")})
    sizes.set(node, {"font-size": size, "line-height": line, "margin-bottom": margin_bottom})
    bound = _binding(result, source["id"], "text")
    if bound is not None:
        result["bindings"].append({"id": f"touch.{ident}.text", "node": ident, "property": "text", "value": bound["value"]})
    return node


def _touch_mods_dialog(result: dict, modal: dict, theme: TouchTheme) -> bool:
    """Touch-native MODS list dialog on title.rui: scrollable mod rows,
    selected mod details, LOAD MOD and CANCEL inside a Section 6 card."""
    ident = modal["id"]
    stage = _find(modal, f"{ident}-stage")
    if stage is None:
        return False
    bindings = result.setdefault("bindings", [])
    timelines = result.setdefault("timelines", [])
    sizes = Sizes(bindings)
    hide_in_touch(result, stage["id"])

    title_node = label(f"touch-{ident}-title", "#str_200010", {"position": keyword("relative"), "display": keyword("block"),
                       "width": length(100, "%"), "font-family": font(theme.face), "color": colour(list(theme.text)),
                       "white-space": keyword("normal"), "pointer-events": keyword("none")})
    sizes.set(title_node, {"font-size": 18, "line-height": 24, "padding-left": 16, "padding-bottom": 8})
    mark = _marker_node(sizes, f"touch-{ident}-mark", theme, rgb(theme.marker), left=0, top=6, size=7, opacity=0.9)
    hrule = vector(f"touch-{ident}-hrule", {**absolute(left=0, bottom=0, right=0, height=1.5), "pointer-events": keyword("none")}, [
        path("hrule", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.55)), 1.2))])
    header = sizes.set(group(f"touch-{ident}-head", {"position": keyword("relative"), "display": keyword("block"), "width": length(100, "%")},
                       [mark, title_node, hrule]), {"margin-bottom": 12})

    rows = []
    for index in range(b.MOD_ROWS):
        rid = f"touch-mods-row-{index}"
        row_btn = button(sizes, timelines, rid, "#str_230030", {"event": f"modsRow{index}"},
                         theme=theme, font_size=15, line_height=20, pad_y=12)
        row_btn["properties"]["display"] = keyword("none")
        bindings.append({"id": f"touch.{rid}.display", "node": rid, "property": "display",
                         "value": {"op": "select", "args": [{"op": "<", "args": [index, {"state": "mods.count"}]}, "block", "none"]}})
        bindings.append({"id": f"touch.{rid}-label.text", "node": f"{rid}-label", "property": "text",
                         "value": {"state": f"mods.row{index}.name"}})
        cx, cy = _cut_dims(sizes, theme)
        cut = [(0, 0), ({"fraction": 1}, 0), ({"fraction": 1}, {"fraction": 1}), (cx, {"fraction": 1}), (0, {"fraction": 1, "dp": -cy})]
        sel = vector(f"{rid}-chosen", {**b.FULL, "display": keyword("none"), "pointer-events": keyword("none")}, [
            path("chosen", cut, fill=solid(rgb(theme.hot, 0.22)), stroke=stroke(solid(rgb(theme.hot)), 2))])
        row_btn["children"].insert(1, sel)
        bindings.append({"id": f"touch.{rid}-chosen.display", "node": f"{rid}-chosen", "property": "display",
                         "value": {"op": "select", "args": [{"op": "==", "args": [{"state": "mods.selected"}, index]}, "block", "none"]}})
        rows.append(row_btn)

    list_box = sizes.set(group(f"touch-{ident}-list", {"position": keyword("relative"), "display": keyword("block"),
                               "width": length(100, "%"), "overflow": keyword("auto")}, rows),
                         {"max-height": 220, "margin-bottom": 10})

    details = []
    for detail_key, label_key in b.MODS_DETAILS:
        did = f"touch-mods-{detail_key}"
        cap = label(f"{did}-k", label_key, {"position": keyword("relative"), "display": keyword("block"), "flex-shrink": number(0),
                    "font-family": font("lowpixel"), "color": colour(list(theme.text_dim)), "white-space": keyword("nowrap")})
        sizes.set(cap, {"font-size": 13, "line-height": 18, "margin-right": 8})
        val = label(f"{did}-v", "#str_230030", {"position": keyword("relative"), "display": keyword("block"),
                    "flex-grow": number(1), "flex-shrink": number(1), "min-width": length(0),
                    "font-family": font("lowpixel"), "color": colour(list(theme.text)), "white-space": keyword("nowrap"),
                    "overflow": keyword("hidden"), "text-overflow": keyword("ellipsis")})
        sizes.set(val, {"font-size": 13, "line-height": 18})
        bindings.append({"id": f"touch.{did}-v.text", "node": f"{did}-v", "property": "text", "value": {"state": f"mods.{detail_key}"}})
        details.append(group(did, {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                   "width": length(100, "%")}, [cap, val]))
    detail_box = sizes.set(group(f"touch-{ident}-details", {"position": keyword("relative"), "display": keyword("block"),
                                 "width": length(100, "%")}, details), {"margin-bottom": 12})

    load_btn = twin(result, sizes, f"{ident}_yes", theme=theme, primary=True)
    cancel_btn = twin(result, sizes, f"{ident}_no", theme=theme)
    frame = touch_card_frame(f"touch-{ident}-frame", theme, sizes, header_h=44)
    card = sizes.set(group(f"touch-{ident}-card", {"position": keyword("relative"), "display": keyword("block"),
                           "max-width": length(100, "%"), "margin-left": keyword("auto"), "margin-right": keyword("auto"),
                           "box-sizing": keyword("border-box")},
                           [frame, header, list_box, detail_box, load_btn, cancel_btn]),
                     {"width": COLUMN_DP, "padding-left": 18, "padding-right": 18, "padding-top": 14, "padding-bottom": 8})
    layer = sizes.set(group(f"touch-{ident}", {**b.FULL, "display": keyword("none"), "overflow": keyword("auto"),
                            "box-sizing": keyword("border-box"), "flex-direction": keyword("column"),
                            "justify-content": keyword("center")}, [card]),
                      {"padding-left": MARGIN_DP, "padding-right": MARGIN_DP, "padding-top": 20, "padding-bottom": 20})
    shown = {"op": "&&", "args": [TOUCH, {"state": f"{ident}.contents"}]}
    bindings.append({"id": f"touch.{ident}.display", "node": layer["id"], "property": "display",
                     "value": {"op": "select", "args": [shown, "flex", "none"]}})
    modal["children"].append(layer)
    shown_event = result.get("events", {}).get(f"{ident}Shown")
    if shown_event is not None:
        shown_event.append({"op": "if", "condition": TOUCH, "then": [{"op": "focus", "control": f"touch-{ident}_no"}]})
    return True


def touch_dialog(result: dict, modal: dict, *, theme: TouchTheme = MARINE_THEME) -> bool:
    """The confirmation modal `modal` (confirmation()) as an authentic Quake 4
    Section 6 touch card in the touch variant."""
    ident = modal["id"]
    if ident == "modsModal":
        return _touch_mods_dialog(result, modal, theme)
    stage, contents = _find(modal, f"{ident}-stage"), _find(modal, f"{ident}-contents")
    if stage is None or contents is None:
        return False
    controls = [node for node in walk_nodes(contents) if "control" in node]
    if not controls or any(node["control"].get("role") != "button" for node in controls):
        return False
    bindings = result.setdefault("bindings", [])
    sizes = Sizes(bindings)
    hide_in_touch(result, stage["id"])
    parts = []
    title = _find(contents, f"{ident}-title")
    if title is not None:
        t_node = _text_twin(result, sizes, title, f"touch-{ident}-title", theme.face, 18, 24, list(theme.text), margin_bottom=0)
        sizes.set(t_node, {"padding-left": 16, "padding-bottom": 8})
        mark = _marker_node(sizes, f"touch-{ident}-mark", theme, rgb(theme.marker), left=0, top=6, size=7, opacity=0.9)
        hrule = vector(f"touch-{ident}-hrule", {**absolute(left=0, bottom=0, right=0, height=1.5), "pointer-events": keyword("none")}, [
            path("hrule", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.55)), 1.2))])
        parts.append(sizes.set(group(f"touch-{ident}-head", {"position": keyword("relative"), "display": keyword("block"),
                           "width": length(100, "%")}, [mark, t_node, hrule]), {"margin-bottom": 14}))
    body = _find(contents, f"{ident}-body")
    if body is not None:
        parts.append(_text_twin(result, sizes, body, f"touch-{ident}-body", "lowpixel", 16, 22, list(theme.text_dim), margin_bottom=16))
    for index, control in enumerate(controls):
        twin_node = twin(result, sizes, control["id"], theme=theme, primary=(index == 0 and len(controls) > 1))
        bound = _binding(result, f"{control['id']}-label", "text")
        if bound is not None:
            result["bindings"].append({"id": f"touch.{twin_node['id']}-label.text", "node": f"{twin_node['id']}-label",
                                       "property": "text", "value": bound["value"]})
        parts.append(twin_node)
    frame = touch_card_frame(f"touch-{ident}-frame", theme, sizes, header_h=44 if title is not None else None)
    card = sizes.set(group(f"touch-{ident}-card", {"position": keyword("relative"), "display": keyword("block"), "max-width": length(100, "%"),
                                                   "margin-left": keyword("auto"), "margin-right": keyword("auto"),
                                                   "box-sizing": keyword("border-box")}, [frame, *parts]),
                     {"width": COLUMN_DP, "padding-left": 18, "padding-right": 18, "padding-top": 14, "padding-bottom": 8})
    layer = sizes.set(group(f"touch-{ident}", {**b.FULL, "display": keyword("none"), "overflow": keyword("auto"),
                                               "box-sizing": keyword("border-box"), "flex-direction": keyword("column"),
                                               "justify-content": keyword("center")}, [card]),
                      {"padding-left": MARGIN_DP, "padding-right": MARGIN_DP, "padding-top": 20, "padding-bottom": 20})
    shown = {"op": "&&", "args": [TOUCH, {"state": f"{ident}.contents"}]}
    bindings.append({"id": f"touch.{ident}.display", "node": layer["id"], "property": "display",
                     "value": {"op": "select", "args": [shown, "flex", "none"]}})
    modal["children"].append(layer)
    initial = modal["modal"]["initialFocus"]
    shown_event = result.get("events", {}).get(f"{ident}Shown")
    if shown_event is not None and _find(layer, f"touch-{initial}") is not None:
        shown_event.append({"op": "if", "condition": TOUCH, "then": [{"op": "focus", "control": f"touch-{initial}"}]})
    return True


def touch_dialogs(result: dict, *, theme: TouchTheme | None = None) -> dict:
    """Every confirmation modal of `result` with its touch card."""
    theme = theme or theme_for(result.get("id", ""))
    declare_sources(result)
    for node in list(walk_nodes(result["root"])):
        if "modal" in node:
            touch_dialog(result, node, theme=theme)
    return result


def touch_message_box() -> dict:
    """The message box (retained_msgbox) in the touch variant, the document
    the adapter loads for guis/menu/msgbox.rui there: authentic Section 6
    chamfered card, header band, typed field and up to three open-cut buttons."""
    from retained_create_server import text_row
    from retained_msgbox import ENTRY_BYTES
    theme = MARINE_THEME
    doc = Document("openq4.msgbox")
    for name in ("title", "message", "left", "right", "mid", "str_entry"):
        doc.state[name] = {"type": "string", "initial": ""}
    for name in ("visible_msgbox", "visible_waitbox", "visible_left", "visible_right", "visible_mid", "visible_entry"):
        doc.state[name] = {"type": "boolean", "initial": False}
    for verb in ("msgLeft", "msgRight", "msgMid"):
        doc.session(verb, verb)
    sizes = Sizes(None)
    timelines = doc.timelines.items
    title_text = label("msg-title", "#str_230030", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font(theme.face), "font-size": length(18), "line-height": length(24),
        "color": colour(list(theme.text)), "white-space": keyword("pre-wrap"), "padding-left": length(16),
        "padding-bottom": length(8), "pointer-events": keyword("none")})
    mark = _marker_node(sizes, "msg-mark", theme, rgb(theme.marker), left=0, top=6, size=7, opacity=0.9)
    hrule = vector("msg-hrule", {**absolute(left=0, bottom=0, right=0, height=1.5), "pointer-events": keyword("none")}, [
        path("hrule", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.55)), 1.2))])
    header = group("msg-head", {"position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
                                "margin-bottom": length(14)}, [mark, title_text, hrule])
    body = label("msg-body", "#str_230030", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font("lowpixel"), "font-size": length(16), "line-height": length(22),
        "color": colour(list(theme.text_dim)), "white-space": keyword("pre-wrap"),
        "margin-bottom": length(16), "pointer-events": keyword("none")})
    doc.bind("msg-title.text", "msg-title", "text", {"state": "title"})
    doc.bind("msg-body.text", "msg-body", "text", {"state": "message"})
    doc.events["msgEntered"] = [{"op": "action", "action": "msgLeft"}]
    field = text_row(doc, "msg-entry", "#str_04321", ROW_W_DP - 16, 29, "str_entry", "msgEntered", ENTRY_BYTES, ROW_H_DP,
                     allow_empty=True, caption=False)
    field["properties"]["width"] = length(100, "%")
    entry = group("msg-entry-rows", {"position": keyword("relative"), "display": keyword("none"), "flex-direction": keyword("column"),
                                     "height": length(ROW_H_DP), "margin-bottom": length(14)}, [field])
    doc.bind("msg-entry-rows.display", "msg-entry-rows", "display", {"op": "select", "args": [{"state": "visible_entry"}, "flex", "none"]})
    answers = []
    for index, (ident, event, shown, said) in enumerate((("msg_yes", "msgPickLeft", "visible_left", "left"),
                                                         ("msg_no", "msgPickRight", "visible_right", "right"),
                                                         ("msg_mid", "msgPickMid", "visible_mid", "mid"))):
        node = button(sizes, timelines, ident, "#str_230030", {"event": event}, theme=theme, primary=(index == 0))
        node["properties"]["display"] = keyword("none")
        doc.bind(f"{ident}.display", ident, "display", {"op": "select", "args": [{"state": shown}, "block", "none"]})
        doc.bind(f"{ident}-label.text", f"{ident}-label", "text", {"state": said})
        answers.append(node)
    doc.events["msgPickLeft"] = [{"op": "action", "action": "msgLeft"}]
    doc.events["msgPickMid"] = [{"op": "action", "action": "msgMid"}]
    doc.events["msgPickRight"] = [{"op": "if", "condition": {"state": "visible_right"}, "then": [{"op": "action", "action": "msgRight"}],
                                   "else": [{"op": "if", "condition": {"state": "visible_mid"},
                                             "then": [{"op": "action", "action": "msgMid"}]}]}]
    doc.events["msgFocus"] = [{"op": "if", "condition": {"state": "visible_entry"}, "then": [{"op": "focus", "control": "msg-entry"}],
                               "else": [{"op": "if", "condition": {"state": "visible_mid"}, "then": [{"op": "focus", "control": "msg_mid"}],
                                         "else": [{"op": "if", "condition": {"state": "visible_right"},
                                                   "then": [{"op": "focus", "control": "msg_no"}]}]}]}]
    doc.events["onActivate"] = [{"op": "call", "event": "msgFocus"}]
    doc.events["Prompt"] = [{"op": "setState", "values": {"str_entry": ""}}]
    doc.events["onBack"] = [{"op": "call", "event": "msgPickRight"}]
    frame = touch_card_frame("msg-frame", theme, sizes, header_h=44)
    card = group("msg-card", {"position": keyword("relative"), "display": keyword("block"), "width": length(COLUMN_DP),
                              "max-width": length(100, "%"), "margin-left": keyword("auto"), "margin-right": keyword("auto"),
                              "box-sizing": keyword("border-box"), "padding-left": length(18), "padding-right": length(18),
                              "padding-top": length(14), "padding-bottom": length(8)}, [frame, header, body, entry, *answers])
    layer = group("msg-layer", {**b.FULL, "display": keyword("flex"), "flex-direction": keyword("column"),
                                "justify-content": keyword("center"), "overflow": keyword("auto"), "box-sizing": keyword("border-box"),
                                "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP), "padding-top": length(20),
                                "padding-bottom": length(20)}, [card])
    root = group("screen", {**b.FULL, "background-color": colour([0, 0, 0, 0.65]), "font-family": font(theme.face),
                            "font-size": length(16), "color": colour([1, 1, 1, 0.85])}, [layer])
    result = doc.build(root)
    result.pop("canvas", None)
    return result


# ------------------------------------------------------------ settings pages

@contextlib.contextmanager
def touch_geometry():
    """The settings modules build their rows ROW_W_DP wide and ROW_H_DP tall
    while it holds, with touch-sized 46 dp choice popup rows and clean plain
    sliders (without cramped desktop numeric text boxes), and the settings
    dialogs MODAL_DP wide. A module that imports one of these names must be
    listed here, and must read it as it builds, never into a constant of its
    own at import."""
    import retained_audio
    import retained_controls
    import retained_create_server
    import retained_game
    import retained_mp_menus
    import retained_mp_preferences
    import retained_settings_rows
    import retained_storage
    import retained_system
    import retained_vr
    values = {
        "COLUMN_W": ROW_W_DP / U, "ROW_PITCH": ROW_H_DP / U, "FINE_STEPS": float("inf"),
        "NOTE_W": ROW_W_DP - 29, "TOUCH_MARKS": True, "TOUCH_PAIR_PLAIN": True,
        "CHOICE_OPTION_H": 46.0, "CHOICE_OPTION_TEXT": 16.0, "CHOICE_VISIBLE_ROWS": 6,
        "CHOICE_SCROLL_W": 10.0, "TOUCH_CHOICE_POPUP": True, "MODAL_W": MODAL_DP,
    }
    saved = []
    for module in (retained_settings_rows, retained_game, retained_controls, retained_audio, retained_vr, retained_storage,
                   retained_system, retained_mp_preferences, retained_mp_menus, retained_create_server):
        for name, value in values.items():
            if hasattr(module, name):
                saved.append((module, name, getattr(module, name)))
                setattr(module, name, value)
        for name in ("value_column", "rows_value_column", "keys_column"):
            if hasattr(module, name):
                original = getattr(module, name)
                saved.append((module, name, original))
                setattr(module, name, lambda *args, original=original: min(original(*args), ROW_W_DP - VALUE_ROOM_DP))
    try:
        yield
    finally:
        for module, name, value in saved:
            setattr(module, name, value)


def _centre_sliders(row: dict) -> None:
    """A slider's track and number stand at the top of value_row's row; the
    touch rows are taller, so they move to its middle, as its check box and
    chevron are."""
    from retained_mp_menus import VOTE_ROW_H
    for node in walk_nodes(row):
        if node.get("control", {}).get("role") == "slider":
            middle = (ROW_H_DP - VOTE_ROW_H) / 2
            for child in node.get("children", []):
                if child["id"] in (f"{node['id']}-track", f"{node['id']}-value") and child["properties"].get("top") == length(0):
                    child["properties"]["top"] = length(middle)


def _is_note(item: dict) -> bool:
    """A line of text among the rows (a status, a hint): nothing to touch."""
    return not any("control" in node for node in walk_nodes(item))


def _units(prefix: str, ident: str, side: int, column: list) -> list:
    """The column's rows and headings, each note joined to the row before
    it, so that the two stay together however many rows stand abreast."""
    units: list = []
    for item in column:
        if isinstance(item, tuple) or not _is_note(item) or not units or isinstance(units[-1], tuple):
            units.append(item if isinstance(item, tuple) else [item])
            continue
        item["properties"].pop("height", None)
        item["properties"]["width"] = length(ROW_W_DP - 29)
        item["properties"]["margin-top"] = length(4)
        units[-1].append(item)
    laid = []
    for unit in units:
        if isinstance(unit, tuple) or len(unit) == 1:
            laid.append(unit if isinstance(unit, tuple) else unit[0])
            continue
        laid.append(group(f"{unit[0]['id']}-unit", {"position": keyword("relative"), "display": keyword("block"),
                                                    "width": length(ROW_W_DP), "max-width": length(100, "%"),
                                                    "flex-shrink": number(0)}, unit))
    return laid


def touch_header(doc: Document, back_id: str, title_key: str, *, back_event: str = "touchBack",
                 title_value=None, theme: TouchTheme = MARINE_THEME, extra_trailing: list = ()) -> dict:
    """A crisp Quake 4 touch page header: responsive Back button with leading
    '<' chevron, corner marker, page/category title, optional trailing controls
    and family rule."""
    sizes = Sizes(None)
    back = button(sizes, doc.timelines.items, back_id, "#str_230045", {"event": back_event},
                  width="auto", theme=theme, chevron="left", font_size=14, line_height=20, pad_y=12, nowrap=True, margin_bottom=0)
    back["properties"].update({"margin-right": length(10), "min-width": length(96), "max-width": length(52, "%")})
    mark = _marker_node(sizes, "touch-header-mark", theme, rgb(theme.marker), left=0, top=0, size=7, opacity=0.85)
    mark["properties"].update({"position": keyword("relative"), "left": length(0), "top": length(0),
                               "margin-right": length(8), "flex-shrink": number(0)})
    title = label("touch-page-title", title_key, {"position": keyword("relative"), "display": keyword("block"),
                  "flex-grow": number(1), "flex-shrink": number(1), "min-width": length(0),
                  "font-family": font(theme.face), "font-size": length(18), "line-height": length(26),
                  "color": colour(list(theme.text)), "white-space": keyword("nowrap"), "overflow": keyword("hidden"),
                  "text-overflow": keyword("ellipsis"), "pointer-events": keyword("none")})
    if title_value is not None:
        doc.bind("touch-page-title.text", "touch-page-title", "text", title_value)
    rule = vector("touch-header-rule", {**absolute(left=0, bottom=0, right=0, height=1.5), "pointer-events": keyword("none")}, [
        path("rule", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False,
             stroke=stroke(solid(rgb(theme.rail_card, 0.75)), 1.5))])
    return group("touch-header", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                  "align-items": keyword("center"), "width": length(100, "%"), "min-height": length(HEADER_DP),
                                  "box-sizing": keyword("border-box"), "padding-left": length(8), "padding-right": length(12),
                                  "padding-top": length(4), "padding-bottom": length(4), "flex-shrink": number(0), "opacity": number(1),
                                  "background-color": colour(list(theme.header_bg))}, [rule, back, mark, title, *extra_trailing])


def touch_footer(ident: str, message: dict, action: dict, *, theme: TouchTheme = MARINE_THEME) -> dict:
    """A page's footer under its lists: the page's status `message` beside
    its main button `action` (a button()), wrapping cleanly on narrow phones."""
    action["properties"].update({"flex-grow": number(1), "max-width": length(360), "margin-bottom": length(0)})
    message["properties"].update({"position": keyword("relative"), "display": keyword("block"), "flex-grow": number(1),
                                  "flex-shrink": number(1), "min-width": length(160), "margin-right": length(12),
                                  "pointer-events": keyword("none")})
    rule = vector(f"{ident}-rule", {**absolute(left=0, top=0, right=0, height=1.5)}, [
        path("rule", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.75)), 1.5))])
    return group(ident, {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                         "flex-wrap": keyword("wrap"), "align-items": keyword("center"), "justify-content": keyword("flex-end"),
                         "flex-shrink": number(0), "width": length(100, "%"), "box-sizing": keyword("border-box"),
                         "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP), "padding-top": length(FOOTER_PAD_DP),
                         "padding-bottom": length(FOOTER_PAD_DP), "row-gap": length(8), "opacity": number(1),
                         "background-color": colour(list(theme.header_bg))}, [rule, message, action])


def _adapt_touch_overlays(doc: Document, overlays: list, theme: TouchTheme) -> None:
    """Make desktop-authored overlays (confirmation, discard, the settings
    dialogs, controllerTestModal, weaponOrderModal) fit cleanly on 360 dp
    portrait phones in no-canvas touch documents without horizontal clipping."""
    for modal in overlays:
        if "modal" not in modal:
            continue
        ident = modal["id"]
        # SYSTEM's confirmation and discard modals are flex-centred panels —
        # just tighten their max-width and padding so they breathe at 360 dp.
        panel = _find(modal, f"{ident}-panel")
        if panel is not None:
            panel["properties"]["max-width"] = length(100, "%")
            panel["properties"]["width"] = length(COLUMN_DP)
            continue
        # Canvas-centered confirmation() stages (960x720 with margin-left -480)
        # overflow 360 dp touch screens when left untouched. Convert the stage
        # into a full-viewport scrolling flex container that centres the dialog.
        stage = _find(modal, f"{ident}-stage")
        dialog = _find(modal, f"{ident}-dialog")
        if stage is None or dialog is None:
            continue
        stage["properties"] = {
            **b.FULL, "display": keyword("flex"), "flex-direction": keyword("column"),
            "justify-content": keyword("center"), "align-items": keyword("center"),
            "overflow": keyword("auto"), "box-sizing": keyword("border-box"),
            "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP),
            "padding-top": length(16), "padding-bottom": length(16),
        }
        # Remove fixed canvas x/y offsets on the dialog and let it scroll cleanly if wider than phone.
        dlg_w = dialog["properties"].get("width", {}).get("value", COLUMN_DP)
        dlg_h = dialog["properties"].get("height", {}).get("value", 360)
        dialog["properties"].pop("left", None)
        dialog["properties"].pop("top", None)
        dialog["properties"].pop("margin-left", None)
        dialog["properties"]["position"] = keyword("relative")
        dialog["properties"]["flex-shrink"] = number(0)
        if ident in SETTINGS_MODALS:
            # The settings dialogs are built MODAL_DP wide inside
            # touch_geometry(), their frame, rim, glow, energy, title and rows
            # with them, so they keep that width: the stage's margins narrow
            # so a whole one stands on a 360 dp phone, and the lone DONE
            # stands in the middle.
            if dlg_w != MODAL_DP:
                raise SystemExit(f"{ident}: {dlg_w} dp wide, not the {MODAL_DP} dp touch_geometry() builds it at")
            stage["properties"]["padding-left"] = length(MODAL_EDGE_DP)
            stage["properties"]["padding-right"] = length(MODAL_EDGE_DP)
            close_btn = _find(dialog, f"{ident}_close") or _find(dialog, f"{ident}_no")
            if close_btn is not None:
                close_btn["properties"]["left"] = length(round((dlg_w - close_btn["properties"]["width"]["value"]) / 2, 1))
        elif dlg_w > 336:
            # Wrap oversized desktop canvas dialogs (e.g. controllerTestModal
            # 620 dp, weaponOrderModal 600 dp) in a horizontally scrolling
            # container.
            stage["properties"]["align-items"] = keyword("flex-start")
            dialog["properties"]["margin-left"] = keyword("auto")
            dialog["properties"]["margin-right"] = keyword("auto")
            dialog["properties"]["min-height"] = length(dlg_h)


def touch_subpage(doc: Document, prefix: str, title_key: str, tabs: list, *, overlays: list = (), back_event: str | None = None,
                  back_id: str | None = None, back_command: str | None = None, footer: list = (), body: str | None = None,
                  first_focus: dict | None = None, activate=None, theme: TouchTheme = MARINE_THEME, **_unused) -> dict:
    """A settings / subpage in the touch variant: responsive Quake 4 header
    (Back and title) over either a category hub (with '>' chevrons) or a
    scrolling responsive flow of ROW_W_DP (328 dp) rows (1-up at 360 dp, 2-up
    on wider landscape phones and tablets)."""
    sizes = Sizes(None)
    if prefix in ("settings", "audio", "controls", "game"):
        doc.state.setdefault("vrProfile.active", {"type": "boolean", "initial": False})
    timelines = doc.timelines.items
    tabbed = len(tabs) > 1
    bounds = body
    if back_event is None:
        doc.session("back", back_command or f"{prefix}Back")
        leave = [{"op": "action", "action": "back"}]
    elif back_event == "onBack":
        doc.events["touchLeave"] = doc.events.pop("onBack")
        leave = [{"op": "call", "event": "touchLeave"}]
    else:
        leave = [{"op": "call", "event": back_event}]
    doc.state.update({"page.tab": {"type": "number", "initial": 0}, "page.leaving": {"type": "number", "initial": -1},
                      "touch.list": {"type": "boolean", "initial": tabbed}})
    listing = {"state": "touch.list"}
    first = {}
    bodies = []
    for index, (ident, key, columns) in enumerate(tabs):
        items = []
        for side, column in enumerate(columns):
            rest = list(column)
            lead = rest.pop(0) if rest and isinstance(rest[0], tuple) else None
            if lead is not None:
                items.append(heading(sizes, f"{prefix}-{ident}-head-{side}", lead[1], theme=theme, size=16))
            for position, item in enumerate(_units(prefix, ident, side, rest)):
                if isinstance(item, tuple):
                    items.append(heading(sizes, f"{prefix}-{ident}-head-{side}-{position}", item[1], theme=theme, size=16))
                    continue
                item["properties"]["margin-left"] = length(4)
                item["properties"]["margin-right"] = length(4)
                item["properties"]["margin-bottom"] = length(8)
                item["properties"]["max-width"] = length(100, "%")
                _centre_sliders(item)
                items.append(item)
                ctrl = next((node["id"] for node in walk_nodes(item) if "control" in node), None)
                if ctrl is not None:
                    first.setdefault(ident, ctrl)
        rows = group(f"{prefix}-{ident}-flow", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                                "flex-wrap": keyword("wrap"), "justify-content": keyword("center"),
                                                "align-items": keyword("flex-start")}, items)
        body_node = group(f"{prefix}-{ident}-rows", {**absolute(left=0, top=0, right=0, bottom=0), "overflow": keyword("auto"),
                                                     "box-sizing": keyword("border-box"),
                                                     "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP),
                                                     "padding-top": length(8), "padding-bottom": length(24), "display": keyword("none")}, [rows])
        shown = {"op": "&&", "args": [{"op": "==", "args": [{"state": "page.tab"}, index]}, {"op": "!", "args": [listing]}]}
        doc.bind(f"{body_node['id']}.display", body_node["id"], "display", {"op": "select", "args": [shown, "block", "none"]})
        bodies.append(body_node)
    focus = {ident: (first_focus or {}).get(ident, [{"op": "focus", "control": first[ident]}]) for ident, _key, _columns in tabs}
    for index, (ident, key, _columns) in enumerate(tabs):
        doc.events[f"tab_{ident}"] = [{"op": "setState", "values": {"page.tab": index, "touch.list": False}}, *focus[ident]]
        doc.timelines.add(f"place-{ident}", 1, [track("touch-header", "opacity", [(0, number(1)), (1, number(1))])],
                          complete="touchPlaced")
    doc.events["touchPlaced"] = [{"op": "setState", "values": {"touch.list": False}}]
    parts = []
    if tabbed:
        entries = [button(sizes, timelines, f"touch-tab-{ident}", key, {"event": f"tab_{ident}"},
                          width=ROW_W_DP, theme=theme, chevron="right")
                   for ident, key, _columns in tabs]
        flow = group("touch-tabs-flow", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                         "flex-wrap": keyword("wrap"), "justify-content": keyword("center")}, entries)
        for entry in entries:
            entry["properties"]["margin-left"] = length(4)
            entry["properties"]["margin-right"] = length(4)
        listed = group("touch-tabs", {**absolute(left=0, top=0, right=0, bottom=0), "overflow": keyword("auto"),
                                      "box-sizing": keyword("border-box"),
                                      "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP), "padding-top": length(12),
                                      "padding-bottom": length(24), "display": keyword("block")}, [flow])
        doc.bind("touch-tabs.display", "touch-tabs", "display", {"op": "select", "args": [listing, "block", "none"]})
        parts.append(listed)
    title_value = title_key
    for index, (_ident, key, _columns) in reversed(list(enumerate(tabs))):
        if tabbed:
            title_value = {"op": "select", "args": [{"op": "&&", "args": [{"op": "!", "args": [listing]},
                                                                          {"op": "==", "args": [{"state": "page.tab"}, index]}]},
                                                    key, title_value]}
    header = touch_header(doc, back_id or f"{prefix}_back", title_key, back_event="touchBack",
                          title_value=title_value if tabbed else None, theme=theme)
    back_steps = ([{"op": "if", "condition": {"op": "!", "args": [listing]},
                    "then": [{"op": "setState", "values": {"touch.list": True}}, {"op": "focus", "control": f"touch-tab-{tabs[0][0]}"}],
                    "else": leave}] if tabbed else leave)
    doc.events["touchBack"] = back_steps
    doc.events["onBack"] = back_steps
    opening = [{"op": "setState", "values": {"touch.list": tabbed}}]
    opening.append({"op": "focus", "control": f"touch-tab-{tabs[0][0]}"} if tabbed else focus[tabs[0][0]][0])
    doc.events["onActivate"] = activate(opening) if activate else opening
    backdrop = touch_backdrop("touch-backdrop", theme)
    _adapt_touch_overlays(doc, list(overlays), theme)
    lists = [*bodies, *parts]
    if bounds is not None:
        lists = [group(bounds, dict(b.FULL), lists)]
    content = group(f"{prefix}-lists", {"position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
                                        "flex-grow": number(1), "flex-shrink": number(1), "min-height": length(0)}, lists)
    panel = group(f"{prefix}-panel", {**b.FULL, "display": keyword("flex"), "flex-direction": keyword("column")},
                  [header, content, *footer])
    result = doc.build(group("screen", {**b.FULL, "background-color": colour([0, 0, 0, 1])}, [backdrop, panel, *overlays]))
    result.pop("canvas", None)
    return result


def touch_awakening_page(document: dict) -> dict:
    """Carry a touch settings or menu page into The Awakening's glacial cyan
    family (section 13.7)."""
    import retained_awakening as awk
    doc = copy.deepcopy(document)
    awk.recolour(doc)
    # Deepen dark olive backdrops and headers to glacial deep blue.
    bg_node = _find(doc["root"], "touch-backdrop")
    if bg_node is not None and bg_node.get("paths"):
        bg_node["paths"][0]["fill"] = b.linear((0, 0), (0, {"fraction": 1}), [
            (0, list(AWAKENING_THEME.backdrop_top)), (1, list(AWAKENING_THEME.backdrop_bottom))])
    for ident in ("touch-header", "settings-footer"):
        node = _find(doc["root"], ident)
        if node is not None and "background-color" in node.get("properties", {}):
            node["properties"]["background-color"] = colour(list(AWAKENING_THEME.header_bg))
    return doc
