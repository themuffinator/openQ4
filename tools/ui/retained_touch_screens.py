"""Dedicated no-canvas touch screens for single-player, multiplayer hub,
save/load, chapters, arena, demos, server browser, credits, first-boot system
check and on-screen keyboard (docs/dev/ui/interface-variants.md; roadmap
AND-04.3 and AND-04.4).

Every document produced here drops the 720 dp desktop canvas so 1 dp equals
1 physical dp, keeping all interactive targets >= 44-56 dp, preventing any
horizontal clipping on 360 dp portrait phones, adapting naturally to landscape
phones and tablets, and preserving Quake 4's military-instrument craft (open
45-degree cut plates / 30-degree Strogg shoulders, Section 6 asymmetric
chamfered cards, corner markers and Marine/Strogg/Awakening visual families)."""
from __future__ import annotations

import build_retained_screens as b
from build_retained_screens import (
    FULL, OLIVE, ORANGE, VALUE, Document, absolute, colour, font, group, keyword,
    label, length, linear, number, path, picture, rgb, solid, stroke, track,
    transform, typeface, vector,
)
from retained_touch import (
    AWAKENING_THEME, COLUMN_DP, FOOTER_PAD_DP, GAP_DP, HEADER_DP, MARGIN_DP,
    MARINE_THEME, ROW_H_DP, ROW_W_DP, STROGG_THEME, Sizes, TouchTheme,
    _chevron_node, _cut_dims, _marker_node, button, heading, touch_backdrop,
    touch_card_frame, touch_header,
)

PLACEHOLDER = "#str_230030"
ERROR = "#E46D56"
DONE = "#A3EB61"
WARNING = "#E3AD36"


# --------------------------------------------------------- shared touch helpers

def _finish(doc: Document, root: dict) -> dict:
    result = doc.build(root)
    result.pop("canvas", None)
    return result


def _sel(cond, yes, no) -> dict:
    return {"op": "select", "args": [cond, yes, no]}


def _eq(a, b_val) -> dict:
    return {"op": "==", "args": [a, b_val]}


def _ne(a, b_val) -> dict:
    return {"op": "!=", "args": [a, b_val]}


def _and(a, b_val) -> dict:
    return {"op": "&&", "args": [a, b_val]}


def _or(a, b_val) -> dict:
    return {"op": "||", "args": [a, b_val]}


def _not(a) -> dict:
    return {"op": "!", "args": [a]}


def _s(name: str) -> dict:
    return {"state": name}


def touch_card(ident: str, theme: TouchTheme, children: list, *,
               header_h: float | None = None, margin_bottom: float = 10.0,
               pad_x: float = 14.0, pad_y: float = 12.0,
               display: str = "block", max_width: float | None = None) -> dict:
    """A Section 6 asymmetric chamfered card in 1:1 physical dp."""
    sizes = Sizes(None)
    frame = touch_card_frame(f"{ident}-frame", theme, sizes, header_h=header_h)
    props = {
        "position": keyword("relative"), "display": keyword(display),
        "width": length(100, "%"), "box-sizing": keyword("border-box"),
        "padding-left": length(pad_x), "padding-right": length(pad_x),
        "padding-top": length(pad_y), "padding-bottom": length(pad_y),
        "margin-bottom": length(margin_bottom), "flex-shrink": number(0),
    }
    if max_width is not None:
        props["max-width"] = length(max_width)
    return group(ident, props, [frame, *children])


def touch_chip(doc: Document, ident: str, key: str, control: dict, *,
               theme: TouchTheme = MARINE_THEME, active=None,
               font_size: float = 13.0, min_h: float = 42.0,
               trailing: list = (), margin_right: float = 6.0,
               margin_bottom: float = 6.0) -> dict:
    """A 42 dp+ chamfered filter/sort/tab touch chip (open bottom-leading cut)."""
    cut = 8.0
    shape = [(0, 0), ({"fraction": 1}, 0), ({"fraction": 1}, {"fraction": 1}),
             (cut, {"fraction": 1}), (0, {"fraction": 1, "dp": -cut})]
    rail_pts = [(0.75, 0), (0.75, {"fraction": 1, "dp": -cut}),
                (cut, {"fraction": 1, "dp": -0.75}), ({"fraction": 1}, {"fraction": 1, "dp": -0.75})]
    base = vector(f"{ident}-plate", {**FULL, "pointer-events": keyword("none")}, [
        path("bg", shape, fill=solid(list(theme.plate_bg))),
        path("tint", shape, fill=solid(rgb(theme.rail, 0.16))),
        path("rail", rail_pts, closed=False, stroke=stroke(solid(rgb(theme.rail_bright, 0.72)), 1.3)),
    ])
    lit = vector(f"{ident}-lit", {**FULL, "display": keyword("none"), "pointer-events": keyword("none")}, [
        path("bg", shape, fill=solid(rgb(theme.hot, 0.24))),
        path("rail", shape, stroke=stroke(solid(rgb(theme.hot, 0.95)), 1.6)),
    ])
    if active is not None:
        doc.bind(f"{ident}-lit.display", f"{ident}-lit", "display", _sel(active, "block", "none"))
    hot = vector(f"{ident}-hot", {**FULL, "opacity": number(0), "pointer-events": keyword("none")}, [
        path("wash", shape, fill=solid(rgb(theme.hot, 0.25)))])
    cap = label(f"{ident}-label", key, {
        "position": keyword("relative"), "display": keyword("block"),
        "font-family": font("lowpixel"), "font-size": length(font_size), "line-height": length(18),
        "color": colour(list(theme.text)), "white-space": keyword("nowrap"),
        "pointer-events": keyword("none"),
    })
    row = group(f"{ident}-row", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "align-items": keyword("center"), "justify-content": keyword("center"),
        "pointer-events": keyword("none"),
    }, [cap, *trailing])
    rest_c = list(theme.text)
    hot_c = rgb(theme.hot)
    dis_c = list(theme.text_disabled)
    ids = doc.states(ident, {
        "default": [(f"{ident}-hot", "opacity", number(0)), (f"{ident}-label", "color", colour(rest_c))],
        "hover": [(f"{ident}-hot", "opacity", number(0.65)), (f"{ident}-label", "color", colour(hot_c))],
        "focus": [(f"{ident}-hot", "opacity", number(0.9)), (f"{ident}-label", "color", colour(hot_c))],
        "pressed": [(f"{ident}-hot", "opacity", number(1)), (f"{ident}-label", "color", colour(hot_c))],
        "disabled": [(f"{ident}-hot", "opacity", number(0)), (f"{ident}-label", "color", colour(dis_c))],
    })
    return group(ident, {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "align-items": keyword("center"), "justify-content": keyword("center"),
        "min-height": length(min_h), "padding-left": length(12), "padding-right": length(12),
        "padding-top": length(6), "padding-bottom": length(6),
        "margin-right": length(margin_right), "margin-bottom": length(margin_bottom),
        "box-sizing": keyword("border-box"), "flex-shrink": number(0), "opacity": number(1),
    }, [base, lit, hot, row], control={"role": "button", "label": key, **control, "states": ids})


def touch_list_card(doc: Document, ident: str, label_key: str, control: dict, children: list, *,
                    theme: TouchTheme = MARINE_THEME, selected=None, min_h: float = 56.0,
                    display: str = "none", margin_bottom: float = 8.0) -> dict:
    """A 56-68 dp touch list item plate with chamfered edge, selection highlight
    and leading focus bar."""
    cx, cy = (16.0, 9.0) if theme.strogg else (10.0, 10.0)
    cut = [(0, 0), ({"fraction": 1}, 0), ({"fraction": 1}, {"fraction": 1}),
           (cx, {"fraction": 1}), (0, {"fraction": 1, "dp": -cy})]
    rail = [(0.8, 0), (0.8, {"fraction": 1, "dp": -cy}), (cx, {"fraction": 1, "dp": -0.8}),
            ({"fraction": 1}, {"fraction": 1, "dp": -0.8})]
    base = vector(f"{ident}-plate", {**FULL, "pointer-events": keyword("none")}, [
        path("bg", cut, fill=solid(list(theme.plate_bg))),
        path("tint", cut, fill=linear((0, 0), ({"fraction": 1}, 0), [
            (0, rgb(theme.rail, 0.16)), (0.6, rgb(theme.rail, 0.08)), (1, rgb(theme.rail, 0.02))])),
        path("rail", rail, closed=False, stroke=stroke(linear((0, 0), ({"fraction": 1}, 0), [
            (0, rgb(theme.rail_bright, 0.65)), (0.7, rgb(theme.rail_bright, 0.35)), (1, rgb(theme.rail_bright, 0.10))]), 1.2)),
    ])
    sel_node = vector(f"{ident}-sel", {**FULL, "display": keyword("none"), "pointer-events": keyword("none")}, [
        path("fill", cut, fill=linear((0, 0), ({"fraction": 1}, 0), [
            (0, rgb(theme.hot, 0.28)), (0.7, rgb(theme.hot, 0.10)), (1, rgb(theme.hot, 0.02))])),
        path("bar", [(0, 0), (3.5, 0), (3.5, {"fraction": 1, "dp": -cy}), (0, {"fraction": 1, "dp": -cy})],
             fill=solid(rgb(theme.hot, 0.95))),
        path("edge", cut, stroke=stroke(solid(rgb(theme.hot, 0.90)), 1.6)),
    ])
    if selected is not None:
        doc.bind(f"{ident}-sel.display", f"{ident}-sel", "display", _sel(selected, "block", "none"))
    hot = vector(f"{ident}-hot", {**FULL, "opacity": number(0), "pointer-events": keyword("none")}, [
        path("wash", cut, fill=solid(rgb(theme.hot, 0.18)))])
    ids = doc.states(ident, {
        "default": [(f"{ident}-hot", "opacity", number(0))],
        "hover": [(f"{ident}-hot", "opacity", number(0.6))],
        "focus": [(f"{ident}-hot", "opacity", number(1))],
        "pressed": [(f"{ident}-hot", "opacity", number(1))],
        "disabled": [(f"{ident}-hot", "opacity", number(0))],
    })
    return group(ident, {
        "position": keyword("relative"), "display": keyword(display), "width": length(100, "%"),
        "min-height": length(min_h), "box-sizing": keyword("border-box"),
        "padding-left": length(14), "padding-right": length(12),
        "padding-top": length(8), "padding-bottom": length(8),
        "margin-bottom": length(margin_bottom), "flex-shrink": number(0), "opacity": number(1),
    }, [base, sel_node, hot, *children], control={"role": "button", "label": label_key, **control, "states": ids})


def touch_modal(doc: Document, ident: str, title_key: str, *,
                body_key: str | None = None, body_state: str | None = None,
                extra_contents: list = (),
                yes_key: str | None = None, yes_event: str | None = None, yes_action: str | None = None,
                no_key: str = "#str_200168", no_event: str | None = None,
                close_only: bool = False, initial: str | None = None,
                theme: TouchTheme = MARINE_THEME, max_width: float = COLUMN_DP) -> dict:
    """Section 6 chamfered touch modal with full Show/Hide/Shown/Hidden event
    lifecycle compatible with desktop confirmation() contracts."""
    doc.state[f"{ident}.visible"] = {"type": "boolean", "initial": False}
    sizes = Sizes(None)
    timelines = doc.timelines.items

    mark = _marker_node(sizes, f"{ident}-mark", theme, rgb(theme.marker), left=0, top=6, size=7, opacity=0.9)
    title = label(f"{ident}-title", title_key, {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font(theme.face), "font-size": length(18), "line-height": length(24),
        "color": colour(list(theme.text)), "white-space": keyword("normal"),
        "padding-left": length(16), "padding-bottom": length(8), "pointer-events": keyword("none"),
    })
    hrule = vector(f"{ident}-hrule", {**absolute(left=0, bottom=0, right=0, height=1.5), "pointer-events": keyword("none")}, [
        path("hrule", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.55)), 1.2))])
    head = group(f"{ident}-head", {"position": keyword("relative"), "display": keyword("block"),
                                   "width": length(100, "%"), "margin-bottom": length(14)}, [mark, title, hrule])
    parts = [head]
    if body_key is not None or body_state is not None:
        body = label(f"{ident}-body", body_key or PLACEHOLDER, {
            "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
            "font-family": font("lowpixel"), "font-size": length(15), "line-height": length(21),
            "color": colour(list(theme.text_dim)), "white-space": keyword("normal"),
            "margin-bottom": length(14), "pointer-events": keyword("none"),
        })
        if body_state is not None:
            doc.bind(f"{ident}-body.text", f"{ident}-body", "text", _s(body_state))
        parts.append(body)
    parts.extend(extra_contents)

    cancel_ev = no_event or f"{ident}Hide"
    buttons = []
    if not close_only and (yes_key is not None):
        yes_ctrl = {"event": yes_event} if yes_event else ({"action": yes_action} if yes_action else {"event": f"{ident}Hide"})
        buttons.append(button(sizes, timelines, f"{ident}_yes", yes_key, yes_ctrl, theme=theme, primary=True))
    buttons.append(button(sizes, timelines, f"{ident}_no", no_key, {"event": cancel_ev}, theme=theme,
                          primary=close_only, margin_bottom=0))
    parts.extend(buttons)

    frame = touch_card_frame(f"{ident}-frame", theme, sizes, header_h=44)
    card = group(f"{ident}-card", {
        "position": keyword("relative"), "display": keyword("block"),
        "width": length(max_width), "max-width": length(100, "%"),
        "margin-left": keyword("auto"), "margin-right": keyword("auto"),
        "box-sizing": keyword("border-box"),
        "padding-left": length(18), "padding-right": length(18),
        "padding-top": length(14), "padding-bottom": length(14),
    }, [frame, *parts])
    layer = group(f"{ident}-layer", {
        **FULL, "display": keyword("flex"), "flex-direction": keyword("column"),
        "justify-content": keyword("center"), "overflow": keyword("auto"),
        "box-sizing": keyword("border-box"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP),
        "padding-top": length(20), "padding-bottom": length(20),
    }, [card])
    modal_node = group(ident, {
        **FULL, "display": keyword("none"), "background-color": colour([0, 0, 0, 0.72]),
    }, [layer])
    focus_target = initial or (f"{ident}_no" if not close_only else f"{ident}_no")
    modal_node["modal"] = {"initialFocus": focus_target, "back": cancel_ev}
    doc.bind(f"{ident}.display", ident, "display", _sel(_s(f"{ident}.visible"), "block", "none"))
    doc.events[f"{ident}Shown"] = [{"op": "focus", "control": focus_target}]
    doc.events[f"{ident}Hidden"] = []
    doc.events[f"{ident}Show"] = [
        {"op": "setState", "values": {f"{ident}.visible": True}},
        {"op": "call", "event": f"{ident}Shown"},
    ]
    doc.events[f"{ident}Hide"] = [
        {"op": "setState", "values": {f"{ident}.visible": False}},
        {"op": "call", "event": f"{ident}Hidden"},
    ]
    return modal_node


def _stepper_row(doc: Document, ident: str, label_key: str, value_expr, prev_action: str, next_action: str, *,
                 theme: TouchTheme = MARINE_THEME, prev_enabled=None, next_enabled=None,
                 initial_value: str = PLACEHOLDER) -> dict:
    """Touch stepper (< Value >) with 44 dp minus/plus targets."""
    sizes = Sizes(None)
    tl = doc.timelines.items
    cap = label(f"{ident}-cap", label_key, {
        "position": keyword("relative"), "display": keyword("block"),
        "font-family": font("lowpixel"), "font-size": length(12), "line-height": length(16),
        "color": colour(list(theme.text_dim)), "margin-bottom": length(4), "pointer-events": keyword("none"),
    })
    prev_b = button(sizes, tl, f"{ident}_prev", "#str_42020", {"action": prev_action},
                    width=48, theme=theme, font_size=18, line_height=20, pad_y=11, nowrap=True, margin_bottom=0, marker=False)
    next_b = button(sizes, tl, f"{ident}_next", "#str_42021", {"action": next_action},
                    width=48, theme=theme, font_size=18, line_height=20, pad_y=11, nowrap=True, margin_bottom=0, marker=False)
    for btn in (prev_b, next_b):
        lbl = next(c for c in btn["children"] if c["id"].endswith("-label"))
        lbl["properties"].update({"padding-left": length(0), "padding-right": length(0), "text-align": keyword("center")})
    if prev_enabled is not None:
        doc.bind(f"{ident}_prev.enabled", f"{ident}_prev", "enabled", prev_enabled)
    if next_enabled is not None:
        doc.bind(f"{ident}_next.enabled", f"{ident}_next", "enabled", next_enabled)
    val = label(f"{ident}-val", initial_value, {
        "position": keyword("relative"), "display": keyword("block"),
        "flex-grow": number(1), "flex-shrink": number(1), "min-width": length(0),
        "font-family": font("lowpixel"), "font-size": length(15), "line-height": length(20),
        "color": colour(rgb(theme.value)), "text-align": keyword("center"),
        "white-space": keyword("nowrap"), "overflow": keyword("hidden"), "text-overflow": keyword("ellipsis"),
        "padding-left": length(8), "padding-right": length(8), "pointer-events": keyword("none"),
    })
    doc.bind(f"{ident}-val.text", f"{ident}-val", "text", value_expr)
    ctrl = group(f"{ident}-ctrl", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "align-items": keyword("center"), "width": length(100, "%"),
    }, [prev_b, val, next_b])
    return group(ident, {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "margin-bottom": length(8), "flex-shrink": number(0),
    }, [cap, ctrl])


def _page_shell(doc: Document, ident: str, theme: TouchTheme, header: dict, body_children: list, *,
                footer: list = (), overlays: list = (), max_width: float = 680.0,
                backdrop_node: dict | None = None) -> dict:
    """Standard full-screen no-canvas touch page: backdrop, header, scrolling
    content column, optional sticky footer and overlays."""
    inner = group(f"{ident}-col", {
        "position": keyword("relative"), "display": keyword("block"),
        "width": length(max_width), "max-width": length(100, "%"),
        "margin-left": keyword("auto"), "margin-right": keyword("auto"),
    }, body_children)
    scroll = group(f"{ident}-scroll", {
        "position": keyword("relative"), "display": keyword("block"),
        "width": length(100, "%"), "flex-grow": number(1), "flex-shrink": number(1), "min-height": length(0),
        "overflow": keyword("auto"), "box-sizing": keyword("border-box"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP),
        "padding-top": length(12), "padding-bottom": length(24),
    }, [inner])
    panel = group(f"{ident}-panel", {
        **FULL, "display": keyword("flex"), "flex-direction": keyword("column"), "opacity": number(1),
    }, [header, scroll, *footer])
    bg = backdrop_node if backdrop_node is not None else touch_backdrop("touch-backdrop", theme)
    return _finish(doc, group("screen", {
        **FULL, "background-color": colour([0, 0, 0, 1]),
        "font-family": font(theme.face), "font-size": length(16), "color": colour(list(theme.text)),
    }, [bg, panel, *overlays]))


def _bound_label(doc: Document, ident: str, state: str, *, face: str = "lowpixel", size: float = 14.0,
                 line: float = 19.0, tint: list | None = None, nowrap: bool = False,
                 margin_bottom: float = 2.0, align: str | None = None) -> dict:
    props = {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font(face), "font-size": length(size), "line-height": length(line),
        "color": colour(tint or [1, 1, 1, 0.85]),
        "white-space": keyword("nowrap" if nowrap else "normal"),
        "margin-bottom": length(margin_bottom), "pointer-events": keyword("none"),
    }
    if nowrap:
        props.update({"overflow": keyword("hidden"), "text-overflow": keyword("ellipsis")})
    if align:
        props["text-align"] = keyword(align)
    node = label(ident, PLACEHOLDER, props)
    doc.bind(f"{ident}.text", ident, "text", _s(state))
    return node


def _kv_row(doc: Document, ident: str, label_key: str, state: str, theme: TouchTheme, *,
            val_color: list | None = None) -> dict:
    k = label(f"{ident}-k", label_key, {
        "position": keyword("relative"), "display": keyword("block"),
        "width": length(116), "flex-shrink": number(0), "margin-right": length(8),
        "font-family": font("lowpixel"), "font-size": length(13), "line-height": length(18),
        "color": colour(list(theme.text_dim)), "white-space": keyword("normal"),
    })
    v = label(f"{ident}-v", PLACEHOLDER, {
        "position": keyword("relative"), "display": keyword("block"),
        "flex-grow": number(1), "flex-shrink": number(1), "min-width": length(0),
        "font-family": font("lowpixel"), "font-size": length(14), "line-height": length(18),
        "color": colour(val_color or list(theme.text)), "white-space": keyword("normal"),
    })
    doc.bind(f"{ident}-v.text", f"{ident}-v", "text", _s(state))
    return group(ident, {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "align-items": keyword("flex-start"), "width": length(100, "%"), "margin-bottom": length(4),
    }, [k, v])


# ----------------------------------------------------------- 1. Preset Check

def touch_presetcheck() -> dict:
    """First-boot System Check in 1:1 physical dp: full hardware telemetry,
    9-step performance tier ladder, recommended/current preset summary and
    Apply / Keep Current / Ask Later actions."""
    from retained_preset_check import HARDWARE, STRINGS, TIERS
    theme = MARINE_THEME
    doc = Document("openq4.presetcheck")
    for name in STRINGS:
        doc.state[name] = {"type": "string", "initial": ""}
    for name in ("check_recommendedTier", "check_currentTier"):
        doc.state[name] = {"type": "number", "initial": -1}
    for name in ("check_matches", "check_busy"):
        doc.state[name] = {"type": "boolean", "initial": False}
    for verb in ("presetCheckApply", "presetCheckKeep", "presetCheckLater"):
        doc.session(verb, verb)
    doc.events["checkPickApply"] = [{"op": "action", "action": "presetCheckApply"}]
    doc.events["checkPickKeep"] = [{"op": "action", "action": "presetCheckKeep"}]
    doc.events["checkPickLater"] = [{"op": "action", "action": "presetCheckLater"}]
    doc.events["presetCheckApplying"] = [{"op": "setState", "values": {"check_busy": True}}]
    doc.events["onBack"] = [{"op": "call", "event": "checkPickLater"}]
    doc.events["onActivate"] = [{"op": "focus", "control": "check_yes"}]

    sizes = Sizes(None)
    tl = doc.timelines.items
    mark = _marker_node(sizes, "check-mark", theme, rgb(theme.marker), left=0, top=6, size=7, opacity=0.9)
    title = label("check-title", "#str_232000", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font(theme.face), "font-size": length(19), "line-height": length(25),
        "color": colour(list(theme.text)), "padding-left": length(16), "margin-bottom": length(12),
    })
    head = group("check-head", {"position": keyword("relative"), "display": keyword("block"),
                                "width": length(100, "%")}, [mark, title])
    body = _bound_label(doc, "check-body", "check_body", size=15, line=21, tint=list(theme.text), margin_bottom=12)

    hw_rows = [heading(sizes, "check-hw-head", "#str_232025", theme=theme, size=14)]
    for ident, key in HARDWARE:
        hw_rows.append(_kv_row(doc, f"check-{ident}", key, f"check_{ident}", theme))

    # 9-cell flex performance tier ladder.
    cells = []
    for tier in range(TIERS):
        rest = 0.16 + 0.03 * tier
        base = vector(f"tier-{tier}-bg", {**FULL, "pointer-events": keyword("none")}, [
            path("p", [(4, 0), ({"fraction": 1}, 0), ({"fraction": 1, "dp": -4}, {"fraction": 1}), (0, {"fraction": 1})],
                 fill=solid(rgb(OLIVE, rest)))])
        lit = vector(f"tier-{tier}-lit", {**FULL, "opacity": number(0), "pointer-events": keyword("none")}, [
            path("p", [(4, 0), ({"fraction": 1}, 0), ({"fraction": 1, "dp": -4}, {"fraction": 1}), (0, {"fraction": 1})],
                 fill=solid(rgb(ORANGE, 0.92)))])
        cur = vector(f"tier-{tier}-cur", {**FULL, "opacity": number(0), "pointer-events": keyword("none")}, [
            path("o", [(4, 0.75), ({"fraction": 1, "dp": -0.75}, 0.75), ({"fraction": 1, "dp": -4}, {"fraction": 1, "dp": -0.75}),
                       (0.75, {"fraction": 1, "dp": -0.75})], stroke=stroke(solid([1, 1, 1, 0.95]), 1.6))])
        doc.bind(f"tier-{tier}-lit.opacity", f"tier-{tier}-lit", "opacity", _sel(_eq(_s("check_recommendedTier"), tier), 1, 0))
        doc.bind(f"tier-{tier}-cur.opacity", f"tier-{tier}-cur", "opacity", _sel(_eq(_s("check_currentTier"), tier), 1, 0))
        cells.append(group(f"tier-{tier}", {
            "position": keyword("relative"), "display": keyword("block"), "flex-grow": number(1),
            "height": length(20), "margin-right": length(3 if tier < TIERS - 1 else 0),
        }, [base, lit, cur]))
    ladder_row = group("check-ladder", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "width": length(100, "%"), "margin-bottom": length(4),
    }, cells)
    low = _bound_label(doc, "tier-low", "check_tierLow", size=11, line=15, tint=[1, 1, 1, 0.5], margin_bottom=0)
    high = _bound_label(doc, "tier-high", "check_tierHigh", size=11, line=15, tint=[1, 1, 1, 0.5], margin_bottom=0, align="right")
    low["properties"]["width"] = length(50, "%")
    high["properties"]["width"] = length(50, "%")
    ends = group("check-ends", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                "width": length(100, "%"), "margin-bottom": length(10)}, [low, high])

    preset_rows = [
        heading(sizes, "check-preset-head", "#str_232026", theme=theme, size=14),
        ladder_row, ends,
        _kv_row(doc, "check-rec", "#str_232010", "check_recommended", theme, val_color=rgb(ORANGE)),
        _bound_label(doc, "check-detail", "check_detail", size=13, line=18, tint=list(theme.text_dim), margin_bottom=6),
        _kv_row(doc, "check-cur", "#str_232009", "check_current", theme),
        _bound_label(doc, "check-footer", "check_footer", size=12, line=16, tint=[1, 1, 1, 0.5], margin_bottom=14),
    ]

    busy = label("check-busy", "#str_232022", {
        "position": keyword("relative"), "display": keyword("none"), "width": length(100, "%"),
        "font-family": font(theme.face), "font-size": length(17), "line-height": length(24),
        "color": colour(rgb(ORANGE)), "text-align": keyword("center"), "margin-bottom": length(10),
    })
    doc.bind("check-busy.display", "check-busy", "display", _sel(_s("check_busy"), "block", "none"))

    yes_btn = button(sizes, tl, "check_yes", PLACEHOLDER, {"event": "checkPickApply"}, theme=theme, primary=True)
    doc.bind("check_yes-label.text", "check_yes-label", "text", _s("check_primary"))
    no_btn = button(sizes, tl, "check_no", "#str_232012", {"event": "checkPickKeep"}, theme=theme)
    later_btn = button(sizes, tl, "check_later", "#str_232013", {"event": "checkPickLater"}, theme=theme, margin_bottom=0)
    actions = group("check-actions", {"position": keyword("relative"), "display": keyword("block"),
                                      "width": length(100, "%")}, [yes_btn, no_btn, later_btn])
    doc.bind("check-actions.display", "check-actions", "display", _sel(_s("check_busy"), "none", "block"))

    card = touch_card("check-card", theme, [head, body, *hw_rows, *preset_rows, busy, actions],
                      header_h=46, margin_bottom=0, pad_x=16, pad_y=14, max_width=520)
    card["properties"].update({"margin-left": keyword("auto"), "margin-right": keyword("auto")})
    layer = group("check-layer", {
        **FULL, "display": keyword("block"), "overflow": keyword("auto"), "box-sizing": keyword("border-box"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP),
        "padding-top": length(18), "padding-bottom": length(22),
    }, [card])
    return _finish(doc, group("screen", {
        **FULL, "background-color": colour([0, 0, 0, 1]),
        "font-family": font(theme.face), "font-size": length(16), "color": colour(list(theme.text)),
    }, [touch_backdrop("touch-backdrop", theme), layer]))


# ------------------------------------------- 2. Multiplayer Hub + Player Setup

def touch_multiplayer() -> dict:
    """Dedicated 1:1 physical-dp Multiplayer Hub AND touch Player Setup editor.
    When setup.open is false, displays the Multiplayer navigation hub; when
    setup.open is true, presents the touch Player Setup controls (name, clan,
    FFA/Marine/Strogg 46 dp choice popups + catalog paging, live 3D model
    preview, rotation slider, 7x 44 dp rail swatches, handicap slider)."""
    from retained_create_server import text_row
    from retained_mp_menus import cvar_state, setting_action, value_row
    from retained_mp_page import DEEPER, DESCRIPTION, SECTIONS
    from retained_player_setup import (
        DEFAULT_MODEL_LABEL, MARINE_MODEL_LABEL, MODEL_ROWS, ROTATION_LABEL,
        STROGG_MODEL_LABEL, proposal,
    )
    from retained_touch import _centre_sliders, touch_geometry

    theme = MARINE_THEME
    doc = Document("openq4.multiplayer")
    doc.session("back", "multiplayerBack")
    doc.session("playerSetupClose", "playerSetupClose")
    for _ident, _key, action in SECTIONS:
        doc.session(action, action)
    doc.state["setup.open"] = {"type": "boolean", "initial": False}
    returns = [ident for ident, *_rest in DEEPER] + ["setup"]
    for ident in returns:
        doc.state[f"from_{ident}"] = {"type": "boolean", "initial": False}
    doc.events["onBack"] = [
        {"op": "if", "condition": _s("setup.open"),
         "then": [{"op": "action", "action": "playerSetupClose"}],
         "else": [{"op": "action", "action": "back"}]}
    ]
    doc.events["setupOpen"] = [
        {"op": "setState", "values": {"setup.open": True}},
        {"op": "focus", "control": "setup-name"},
    ]
    doc.events["setupClose"] = [
        {"op": "setState", "values": {"setup.open": False}},
        {"op": "focus", "control": "setup"},
    ]
    # Keep depart / subpageEnter* / subpageReturn / subpageReverse* timelines so
    # session handoffs fade the hub cleanly with zero bleed-through.
    doc.timelines.add("arrive", 120, [track("mp-panel", "opacity", [(0, number(0)), (120, number(1))])])
    doc.timelines.add("rest", 1, [track("mp-panel", "opacity", [(0, number(0)), (1, number(0))])])
    doc.timelines.add("depart", 150, [track("mp-panel", "opacity", [(0, number(1)), (150, number(0))])])
    doc.timelines.add("subpageReturn", 150, [track("mp-panel", "opacity", [(0, number(0)), (150, number(1))])])
    doc.events["depart"] = [{"op": "playTimeline", "timeline": "depart"}]
    doc.events["subpageReturn"] = [{"op": "playTimeline", "timeline": "subpageReturn"}]
    for _ident, _row, _key, timeline in DEEPER:
        doc.timelines.add(timeline, 180, [track("mp-panel", "opacity", [(0, number(1)), (150, number(0)), (180, number(0))])])
        doc.events[timeline] = [{"op": "playTimeline", "timeline": timeline}]
    for duration in b.SUBPAGE_REVERSE_MS:
        doc.timelines.add(f"subpageReverse{duration}", duration,
                          [track("mp-panel", "opacity", [(0, number(0)), (duration, number(1))])])
        doc.events[f"subpageReverse{duration}"] = [{"op": "playTimeline", "timeline": f"subpageReverse{duration}"}]
    doc.events["onActivate"] = [
        {"op": "setState", "values": {"setup.open": False}},
        {"op": "playTimeline", "timeline": "arrive"},
        {"op": "focus", "control": "join"},
        *[{"op": "if", "condition": _s(f"from_{ident}"), "then": [{"op": "focus", "control": ident}]} for ident in returns],
    ]
    doc.events["onDeactivate"] = [
        {"op": "setState", "values": {"setup.open": False}},
        {"op": "playTimeline", "timeline": "rest"},
    ]

    sizes = Sizes(None)
    tl = doc.timelines.items

    # --- Hub column (shown while !setup.open) ---
    desc = label("mp-desc", DESCRIPTION, {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font("lowpixel"), "font-size": length(14), "line-height": length(20),
        "color": colour(list(theme.text_dim)), "white-space": keyword("normal"), "pointer-events": keyword("none"),
    })
    hub_parts = [touch_card("mp-desc-card", theme, [desc], margin_bottom=12)]
    for ident, key, action in SECTIONS:
        hub_parts.append(button(sizes, tl, ident, key, {"action": action}, theme=theme,
                                primary=(ident == "join"), chevron="right"))
    hub_parts.append(button(sizes, tl, "back", "#str_230045", {"action": "back"}, theme=theme, chevron="left"))
    hub_col = group("mp-hub", {
        "position": keyword("relative"), "display": keyword("block"),
        "width": length(COLUMN_DP), "max-width": length(100, "%"),
        "margin-left": keyword("auto"), "margin-right": keyword("auto"),
    }, hub_parts)
    doc.bind("mp-hub.display", "mp-hub", "display", _sel(_s("setup.open"), "none", "block"))

    # --- Player Setup column (shown while setup.open) ---
    doc.state.update({
        "setup.catalog": {"type": "number", "initial": 0},
        "setup.model_row": {"type": "number", "initial": -1},
        "setup.model_count": {"type": "number", "initial": 0},
        "setup.marine_row": {"type": "number", "initial": -1},
        "setup.marine_count": {"type": "number", "initial": 0},
        "setup.strogg_row": {"type": "number", "initial": -1},
        "setup.strogg_count": {"type": "number", "initial": 0},
        "setup.previous": {"type": "boolean", "initial": False},
        "setup.next": {"type": "boolean", "initial": False},
        "setup.rotation": {"type": "number", "initial": 200},
        "setup.rail": {"type": "number", "initial": -1},
    })
    for state in ("name", "clan", "observed_name", "observed_clan", "observed_model", "observed_marine",
                  "observed_strogg", "observed_rail", "model_name", "body", "head", "skin", "head_skin", "notice"):
        doc.state[f"setup.{state}"] = {"type": "string", "initial": ""}

    # 3D Character preview card
    model_preview = {
        "id": "setup-preview", "type": "model",
        "properties": {"position": keyword("relative"), "display": keyword("block"),
                       "width": length(100, "%"), "height": length(190), "pointer-events": keyword("none")},
        "scene": {
            "parts": [
                {"model": _s("setup.body"), "skin": _s("setup.skin"), "anim": "idle", "animClass": "player_ui_anims"},
                {"model": _s("setup.head"), "skin": _s("setup.head_skin"), "joint": "chest", "anim": "idle",
                 "animClass": _s("setup.head")},
                {"model": "weapon_machinegun_world", "joint": "PST_ATTACHER", "anim": "idle",
                 "animClass": "weapon_blaster_gui"},
            ],
            "origin": [0, 0, -40], "rotation": [0, _s("setup.rotation"), 0], "camera": [-155, 0, -4],
            "lights": [{"origin": [-100, -50, -60], "colour": [0.45, 0.25, 0.125]},
                       {"origin": [-120, 120, 120], "colour": [0.8, 0.9, 1.0]}],
        },
    }
    model_name = _bound_label(doc, "setup-current-model", "setup.model_name", face="marine", size=16, line=22,
                              tint=rgb(VALUE), nowrap=True, margin_bottom=0, align="center")
    preview_card = touch_card("setup-preview-card", theme, [model_preview, model_name], pad_x=10, pad_y=8, margin_bottom=10)

    row_w, val_x, row_h = ROW_W_DP, 160.0, ROW_H_DP
    setup_rows = []
    with touch_geometry():
        for ident, key, field, size, empty in (("name", "#str_200078", "name", 23, False),
                                               ("clan", "#str_200079", "clan", 12, True)):
            node = f"setup-{ident}"
            r = text_row(doc, node, key, row_w, val_x, f"setup.{field}", "unused", size, row_h, allow_empty=empty, color_escapes=True)
            doc.actions.pop(r["control"]["action"])
            r["control"]["action"] = proposal(doc, ident, field, value={"input": "value"},
                                              expected=f"setup.observed_{field}", kind="string")
            setup_rows.append(r)

        options = []
        for idx in range(MODEL_ROWS):
            doc.state[f"setup.model.{idx}.name"] = {"type": "string", "initial": ""}
            options.append((_s(f"setup.model.{idx}.name"), idx))
        act_model = proposal(doc, "model", "model", value={"input": "value"}, expected="setup.observed_model", kind="number")
        setup_rows.append(value_row(doc, "setup-model", "#str_200080", "choice", row_w, val_x,
                                    value=_s("setup.model_row"), action=act_model, entries=options,
                                    count=_s("setup.model_count"), row_h=row_h, placement="screen", wrap=True))

        # Model catalog paging buttons (shown only when catalog spans pages)
        page_btns = []
        for ident, key, val, allowed in (("previous", "#str_42885", -1, "setup.previous"),
                                         ("next", "#str_42886", 1, "setup.next")):
            act = proposal(doc, ident, "page", value=val)
            b_node = button(sizes, tl, f"setup-model-{ident}", key, {"action": act},
                            theme=theme, font_size=14, line_height=18, pad_y=12, nowrap=True, margin_bottom=0)
            b_node["properties"].update({"width": length(48, "%"), "flex-grow": number(1),
                                         "margin-right": length(8 if val < 0 else 0)})
            b_node["control"]["context"] = {"op": "numberText", "args": [_s("setup.catalog")]}
            doc.bind(f"setup-model-{ident}.enabled", f"setup-model-{ident}", "enabled", _s(allowed))
            page_btns.append(b_node)
        pages_row = group("setup-model-pages", {
            "position": keyword("relative"), "display": keyword("none"), "flex-direction": keyword("row"),
            "width": length(row_w), "max-width": length(100, "%"), "margin-bottom": length(8), "flex-shrink": number(0),
        }, page_btns)
        doc.bind("setup-model-pages.display", "setup-model-pages", "display",
                 _sel(_or(_s("setup.previous"), _s("setup.next")), "flex", "none"))
        setup_rows.append(pages_row)

        for team, key, field in (("marine", MARINE_MODEL_LABEL, "model_marine"),
                                 ("strogg", STROGG_MODEL_LABEL, "model_strogg")):
            team_opts = [(DEFAULT_MODEL_LABEL, -1)]
            for idx in range(MODEL_ROWS):
                doc.state[f"setup.{team}.{idx}.name"] = {"type": "string", "initial": ""}
                team_opts.append((_s(f"setup.{team}.{idx}.name"), idx))
            t_act = proposal(doc, team, field, value={"input": "value"}, expected=f"setup.observed_{team}", kind="number")
            setup_rows.append(value_row(doc, f"setup-model-{team}", key, "choice", row_w, val_x,
                                        value=_s(f"setup.{team}_row"), action=t_act, entries=team_opts,
                                        count={"op": "+", "args": [_s(f"setup.{team}_count"), 1]},
                                        row_h=row_h, placement="screen", wrap=True))

        rot_act = proposal(doc, "rotation", "rotation", value={"input": "value"}, kind="number")
        setup_rows.append(value_row(doc, "setup-rotation", ROTATION_LABEL, "slider", row_w, val_x,
                                    value=_s("setup.rotation"), action=rot_act, slider=(0, 360, 5, 0),
                                    row_h=row_h, wrap=True))

        # 26 QL rainbow rail colour swatches cleanly wrapped on a Section 6 card!
        from retained_mp_menus import RAIL_SWATCHES
        swatch_nodes = []
        for idx, tint in enumerate(RAIL_SWATCHES):
            sid = f"setup-rail-{idx}"
            selected = _eq(_s("setup.rail"), idx)
            ring = group(f"{sid}-ring", {**absolute(left=1, top=1, width=32, height=32), "box-sizing": keyword("border-box"),
                                         "border-width": length(2), "border-color": colour(rgb(ORANGE)), "opacity": number(0),
                                         "pointer-events": keyword("none")})
            sel_ring = group(f"{sid}-sel", {**absolute(left=1, top=1, width=32, height=32), "box-sizing": keyword("border-box"),
                                            "border-width": length(2), "border-color": colour([1, 1, 1, 0.95]),
                                            "display": keyword("none"), "pointer-events": keyword("none")})
            doc.bind(f"{sid}-sel.display", f"{sid}-sel", "display", _sel(selected, "block", "none"))
            chip = group(f"{sid}-chip", {**absolute(left=5, top=6, width=24, height=22), "background-color": colour([*tint, 1]),
                                         "pointer-events": keyword("none")})
            st = doc.states(sid, {s: [(f"{sid}-ring", "opacity", number(a))]
                                  for s, a in (("default", 0), ("hover", 0.6), ("focus", 1), ("pressed", 1), ("disabled", 0))})
            act = proposal(doc, f"rail{idx}", "rail", value=idx, expected="setup.observed_rail")
            swatch_nodes.append(group(sid, {
                "position": keyword("relative"), "display": keyword("block"),
                "width": length(34), "height": length(34), "margin-right": length(2), "margin-bottom": length(2),
                "flex-shrink": number(0),
            }, [ring, sel_ring, chip], control={
                "role": "button", "label": "#str_200981", "action": act, "states": st,
                "context": {"op": "numberText", "args": [_s("setup.catalog")]},
            }))
        rail_cap = label("setup-rail-label", "#str_200981", {
            "position": keyword("relative"), "display": keyword("block"),
            "font-family": font("lowpixel"), "font-size": length(14), "line-height": length(18),
            "color": colour(list(theme.text)), "margin-bottom": length(6),
        })
        rail_grid = group("setup-rail-grid", {
            "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
            "flex-wrap": keyword("wrap"), "justify-content": keyword("flex-start"), "width": length(100, "%"),
        }, swatch_nodes)
        rail_card = touch_card("setup-rail-card", theme, [rail_cap, rail_grid], pad_x=10, pad_y=8, margin_bottom=8)
        rail_card["properties"]["width"] = length(row_w)
        rail_card["properties"]["max-width"] = length(100, "%")
        setup_rows.append(rail_card)

        setup_rows.append(value_row(doc, "setup-handicap", "#str_223001", "slider", row_w, val_x,
                                    value=cvar_state(doc, "ui_handicap", "number"),
                                    action=setting_action(doc, "ui_handicap", "number"),
                                    slider=(1, 100, 1, 0), row_h=row_h, wrap=True))

    for r in setup_rows:
        r["properties"]["margin-bottom"] = length(8)
        r["properties"]["margin-left"] = length(4)
        r["properties"]["margin-right"] = length(4)
        r["properties"]["max-width"] = length(100, "%")
        _centre_sliders(r)

    rows_flow = group("setup-fields", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "justify-content": keyword("center"), "width": length(100, "%"),
    }, setup_rows)
    notice = _bound_label(doc, "setup-notice", "setup.notice", size=14, line=19, tint=rgb(VALUE), margin_bottom=10)
    close_btn = button(sizes, tl, "setup-close", "#str_230045", {"action": "playerSetupClose"},
                       theme=theme, chevron="left", margin_bottom=0)
    close_wrap = group("setup-close-wrap", {
        "position": keyword("relative"), "display": keyword("block"),
        "width": length(COLUMN_DP), "max-width": length(100, "%"),
        "margin-left": keyword("auto"), "margin-right": keyword("auto"),
    }, [close_btn])
    setup_col = group("setup-panel", {
        "position": keyword("relative"), "display": keyword("none"), "width": length(100, "%"),
    }, [preview_card, rows_flow, notice, close_wrap])
    doc.bind("setup-panel.display", "setup-panel", "display", _sel(_s("setup.open"), "block", "none"))

    title_expr = _sel(_s("setup.open"), "#str_231122", "#str_200002")
    header = touch_header(doc, "mp_back", "#str_200002", back_event="onBack", title_value=title_expr, theme=theme)
    return _page_shell(doc, "mp", theme, header, [hub_col, setup_col], max_width=700)


# ------------------------------------------------ 3 & 4. Load Game & Save Game

def _save_browser_toolbar(doc: Document, prefix: str, theme: TouchTheme) -> dict:
    """Shared filter/sort/clear toolbar for Load Game and Save Game."""
    doc.state.update({
        "browser.sort": {"type": "number", "initial": 0},
        "browser.filter": {"type": "number", "initial": 0},
        "browser.total": {"type": "number", "initial": 0},
        "browser.generation": {"type": "number", "initial": 0},
        "browser.context": {"type": "string", "initial": ""},
    })
    for action, command in (("refresh", "saveListRefresh"), ("sort", "saveListSort"),
                            ("manual", "saveListFilterManual"), ("automatic", "saveListFilterAuto"),
                            ("clearFilters", "saveListClear")):
        doc.session(action, command)
    doc.events["onSecondary"] = [{"op": "action", "action": "refresh"}]
    doc.events["onTertiary"] = [{"op": "action", "action": "sort"}]
    from retained_saves import ROWS
    for row in range(ROWS):
        doc.events[f"browserFocus{row}"] = [{"op": "focus", "control": f"row-{row}"}]
    doc.events["browserFocusRefresh"] = [{"op": "focus", "control": "browser-refresh"}]
    for action, state in (("select", {"op": "+", "args": [_s(f"{prefix}.first"), _s(f"{prefix}.pick")]}),
                          *(([("save", _s("load.selected")), ("delete", _s("load.deleteIndex"))]) if prefix == "load" else [])):
        doc.actions[action]["arguments"].update({
            "index": state,
            "generation": _s("load.deleteGeneration" if action == "delete" else "browser.generation"),
        })

    manual = touch_chip(doc, "browser-manual", "#str_231420", {"action": "manual"}, theme=theme,
                        active=_eq(_s("browser.filter"), 1))
    auto = touch_chip(doc, "browser-automatic", "#str_231421", {"action": "automatic"}, theme=theme,
                      active=_eq(_s("browser.filter"), 2))
    mode = _s("browser.sort")
    asc = _or(_eq(mode, 1), _or(_eq(mode, 2), _eq(mode, 4)))
    up_mark = vector("browser-sort-up", {"position": keyword("relative"), "display": keyword("block"),
                                         "width": length(8), "height": length(8), "margin-left": length(6)}, [
        path("u", [(0, 7), (4, 1), (8, 7)], fill=solid(rgb(theme.hot)))])
    dn_mark = vector("browser-sort-down", {"position": keyword("relative"), "display": keyword("none"),
                                           "width": length(8), "height": length(8), "margin-left": length(6)}, [
        path("d", [(0, 1), (4, 7), (8, 1)], fill=solid(rgb(theme.hot)))])
    doc.bind("browser-sort-up.display", "browser-sort-up", "display", _sel(asc, "block", "none"))
    doc.bind("browser-sort-down.display", "browser-sort-down", "display", _sel(asc, "none", "block"))
    sort_b = touch_chip(doc, "browser-sort", "#str_41557", {"action": "sort"}, theme=theme, trailing=[up_mark, dn_mark])
    doc.bind("browser-sort-label.text", "browser-sort-label", "text",
             _sel({"op": "<", "args": [mode, 2]}, "#str_41557",
                  _sel({"op": "<", "args": [mode, 4]}, "#str_200925", "#str_200926")))
    refresh = touch_chip(doc, "browser-refresh", "#str_200028", {"action": "refresh"}, theme=theme)
    clear = touch_chip(doc, "browser-clear", "#str_231422", {"action": "clearFilters"}, theme=theme, active=_ne(_s("browser.filter"), 0))
    clear["properties"]["display"] = keyword("none")
    doc.bind("browser-clear.display", "browser-clear", "display", _sel(_ne(_s("browser.filter"), 0), "flex", "none"))
    return group("browser-toolbar", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-bottom": length(8),
    }, [manual, auto, sort_b, refresh, clear])


def _touch_save_rows(doc: Document, prefix: str, theme: TouchTheme, chosen_steps: list) -> list:
    from retained_saves import ROWS
    sizes = Sizes(None)
    tl = doc.timelines.items
    newer = button(sizes, tl, "page-newer", "#str_231425", {"action": "newer"}, theme=theme, font_size=14, pad_y=12)
    newer["properties"]["display"] = keyword("none")
    doc.bind("page-newer.display", "page-newer", "display", _sel({"op": ">", "args": [_s(f"{prefix}.first"), 0]}, "block", "none"))

    rows = []
    for index in range(ROWS):
        ident, key = f"row-{index}", f"{prefix}.row{index}"
        doc.state[f"{key}.context"] = {"type": "string", "initial": ""}
        doc.state[f"{key}.name"] = {"type": "string", "initial": ""}
        doc.state[f"{key}.location"] = {"type": "string", "initial": ""}
        save_idx = {"op": "+", "args": [_s(f"{prefix}.first"), index]}
        event = f"{prefix}Row{index}"
        doc.events[event] = [
            {"op": "if", "condition": _eq(_s(f"{prefix}.selected"), save_idx),
             "then": chosen_steps,
             "else": [{"op": "setState", "values": {f"{prefix}.pick": index}}, {"op": "action", "action": "select"}]}
        ]
        name = _bound_label(doc, f"{ident}-name", f"{key}.name", face="lowpixel", size=15, line=20,
                            tint=list(theme.text), nowrap=True, margin_bottom=2)
        loc = _bound_label(doc, f"{ident}-location", f"{key}.location", face="lowpixel", size=13, line=17,
                           tint=list(theme.text_dim), nowrap=True, margin_bottom=0)
        card = touch_list_card(doc, ident, PLACEHOLDER, {"event": event, "context": _s(f"{key}.context")},
                               [name, loc], theme=theme, selected=_eq(_s(f"{prefix}.selected"), save_idx), min_h=56)
        doc.bind(f"{ident}.display", ident, "display",
                 _sel({"op": "<", "args": [save_idx, _s(f"{prefix}.count")]}, "block", "none"))
        rows.append(card)

    older = button(sizes, tl, "page-older", "#str_231426", {"action": "older"}, theme=theme, font_size=14, pad_y=12)
    older["properties"]["display"] = keyword("none")
    doc.bind("page-older.display", "page-older", "display",
             _sel({"op": "<", "args": [{"op": "+", "args": [_s(f"{prefix}.first"), ROWS]}, _s(f"{prefix}.count")]}, "block", "none"))
    return [newer, *rows, older]


def touch_loadgame(theme: TouchTheme = MARINE_THEME) -> dict:
    """Dedicated 1:1 physical-dp Load Game screen (Marine, Strogg or Awakening)."""
    from retained_saves import ROWS
    suffix = "_strogg" if theme.strogg else ("_awakening" if theme.awakening else "")
    doc = Document(f"openq4.loadgame{suffix}")
    doc.state.update({
        "load.ingame": {"type": "boolean", "initial": False},
        "load.count": {"type": "number", "initial": 0},
        "load.first": {"type": "number", "initial": 0},
        "load.selected": {"type": "number", "initial": -1},
        "load.pick": {"type": "number", "initial": -1},
        "load.shot": {"type": "string", "initial": ""},
        "load.date": {"type": "string", "initial": ""},
        "load.time": {"type": "string", "initial": ""},
        "load.skill": {"type": "string", "initial": ""},
        "load.played": {"type": "string", "initial": ""},
        "load.error": {"type": "string", "initial": ""},
        "load.context": {"type": "string", "initial": ""},
        "load.deleteIndex": {"type": "number", "initial": -1},
        "load.deleteGeneration": {"type": "number", "initial": 0},
    })
    for action, command in (("back", "loadBack"), ("select", "loadSelect"), ("save", "loadSave"),
                            ("delete", "loadDelete"), ("newer", "loadNewer"), ("older", "loadOlder"),
                            ("newGame", "loadNewGame"), ("menuResume", "menuResume")):
        doc.session(action, command)
    doc.events["onBack"] = [{"op": "action", "action": "back"}]
    doc.events["onMenuButton"] = [
        {"op": "if", "condition": _s("load.ingame"),
         "then": [{"op": "action", "action": "menuResume"}], "else": [{"op": "action", "action": "back"}]}
    ]
    chosen = {"op": ">=", "args": [_s("load.selected"), 0]}
    sizes = Sizes(None)
    tl = doc.timelines.items

    # Selected save preview card
    shot = picture("load-shot", "", {
        "position": keyword("relative"), "display": keyword("block"),
        "width": length(116), "height": length(87), "margin-right": length(12), "flex-shrink": number(0),
        "background-color": colour([0, 0, 0, 0.6]),
    }, fit="contain")
    doc.bind("load-shot.image", "load-shot", "image", _s("load.shot"))
    dt_row = group("load-dt", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                               "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-bottom": length(2)}, [
        label("load-date", PLACEHOLDER, {"position": keyword("relative"), "display": keyword("block"), "margin-right": length(8),
                                         **typeface("lowpixel", 14, 18, list(theme.text))}),
        label("load-time", PLACEHOLDER, {"position": keyword("relative"), "display": keyword("block"),
                                         **typeface("lowpixel", 14, 18, list(theme.text))}),
    ])
    doc.bind("load-date.text", "load-date", "text", _s("load.date"))
    doc.bind("load-time.text", "load-time", "text", _s("load.time"))
    skill = _bound_label(doc, "load-skill", "load.skill", size=14, line=18, tint=list(theme.text), margin_bottom=2)
    played = _bound_label(doc, "load-played", "load.played", size=13, line=17, tint=list(theme.text_dim), margin_bottom=0)
    meta = group("load-meta", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("column"),
                               "justify-content": keyword("center"), "flex-grow": number(1), "flex-shrink": number(1),
                               "min-width": length(0)}, [dt_row, skill, played])
    top_row = group("load-preview-row", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                         "align-items": keyword("center"), "width": length(100, "%"), "margin-bottom": length(10)},
                    [shot, meta])
    err = _bound_label(doc, "load-error-text", "load.error", size=14, line=19, tint=rgb(ERROR), margin_bottom=8)
    err["properties"]["display"] = keyword("none")
    doc.bind("load-error-text.display", "load-error-text", "display", _sel(_ne(_s("load.error"), ""), "block", "none"))

    go_btn = button(sizes, tl, "load_go", "#str_200001", {"action": "save", "context": _s("load.context")},
                    theme=theme, primary=True, margin_bottom=0)
    del_btn = button(sizes, tl, "load_delete", "#str_200021", {"event": "deleteRequested", "context": _s("load.context")},
                     theme=theme, margin_bottom=0)
    for b_node in (go_btn, del_btn):
        b_node["properties"].update({"flex-grow": number(1), "min-width": length(136)})
        doc.bind(f"{b_node['id']}.enabled", b_node["id"], "enabled", chosen)
    go_btn["properties"]["margin-right"] = length(8)
    act_row = group("load-actions", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "row-gap": length(8), "width": length(100, "%"),
    }, [go_btn, del_btn])
    preview = touch_card("load-preview", theme, [top_row, err, act_row], margin_bottom=10)
    doc.bind("load-preview.display", "load-preview", "display", _sel({"op": ">", "args": [_s("load.count"), 0]}, "block", "none"))

    toolbar = _save_browser_toolbar(doc, "load", theme)
    rows = _touch_save_rows(doc, "load", theme, [{"op": "action", "action": "save"}])

    # Empty state
    filtered = _ne(_s("browser.filter"), 0)
    e_head = label("load-empty-heading", "#str_231100", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font(theme.face), "font-size": length(18), "line-height": length(24),
        "color": colour(list(theme.text)), "margin-bottom": length(6),
    })
    e_text = label("load-empty-text", "#str_231101", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font("lowpixel"), "font-size": length(15), "line-height": length(21),
        "color": colour(list(theme.text_dim)), "white-space": keyword("normal"), "margin-bottom": length(12),
    })
    doc.bind("load-empty-heading.text", "load-empty-heading", "text", _sel(filtered, "#str_231423", "#str_231100"))
    doc.bind("load-empty-text.text", "load-empty-text", "text", _sel(filtered, "#str_231424", "#str_231101"))
    e_new = button(sizes, tl, "load_newgame", "#str_200000", {"action": "newGame"}, theme=theme, primary=True, margin_bottom=0)
    doc.bind("load_newgame.display", "load_newgame", "display", _sel(_or(_s("load.ingame"), filtered), "none", "block"))
    e_clr = button(sizes, tl, "load-empty-clear", "#str_231422", {"action": "clearFilters"}, theme=theme, primary=True, margin_bottom=0)
    e_clr["properties"]["display"] = keyword("none")
    doc.bind("load-empty-clear.display", "load-empty-clear", "display", _sel(filtered, "block", "none"))
    empty = touch_card("load-empty", theme, [e_head, e_text, e_new, e_clr], display="none")
    doc.bind("load-empty.display", "load-empty", "display", _sel(_eq(_s("load.count"), 0), "block", "none"))

    modal = touch_modal(doc, "deleteModal", "#str_200021", body_key="#str_200245",
                        yes_key="#str_200021", yes_event="deleteConfirmed", no_key="#str_200168", theme=theme)
    doc.events["deleteRequested"] = [
        {"op": "setState", "values": {"load.deleteIndex": _s("load.selected"),
                                      "load.deleteGeneration": _s("browser.generation")}},
        {"op": "call", "event": "deleteModalShow"},
    ]
    doc.events["deleteConfirmed"] = [{"op": "call", "event": "deleteModalHide"}, {"op": "action", "action": "delete"}]
    doc.events["onActivate"] = [
        {"op": "focus", "control": "load_back"},
        {"op": "if", "condition": _not(_s("load.ingame")), "then": [{"op": "focus", "control": "load_newgame"}]},
        {"op": "if", "condition": {"op": ">", "args": [_s("load.count"), 0]}, "then": [{"op": "focus", "control": "row-0"}]},
    ]
    doc.events["pagedOlder"] = [{"op": "focus", "control": "row-0"}]
    doc.events["pagedNewer"] = [{"op": "focus", "control": f"row-{ROWS - 1}"}]

    header = touch_header(doc, "load_back", "#str_200001", back_event="onBack", theme=theme)
    return _page_shell(doc, "load", theme, header, [toolbar, preview, empty, *rows], overlays=[modal])


def touch_savegame(theme: TouchTheme = MARINE_THEME) -> dict:
    """Dedicated 1:1 physical-dp Save Game screen (Marine, Strogg or Awakening)."""
    from retained_create_server import text_row
    from retained_saves import NAME_BYTES, ROWS
    from retained_touch import touch_geometry

    suffix = "_strogg" if theme.strogg else ("_awakening" if theme.awakening else "")
    doc = Document(f"openq4.savegame{suffix}")
    doc.state.update({
        "save.count": {"type": "number", "initial": 0},
        "save.first": {"type": "number", "initial": 0},
        "save.selected": {"type": "number", "initial": -1},
        "save.pick": {"type": "number", "initial": -1},
        "save.name": {"type": "string", "initial": ""},
        "save.target": {"type": "string", "initial": ""},
        "save.notice": {"type": "string", "initial": ""},
        "ui.numberDraftsPending": {"type": "boolean", "initial": False},
    })
    for action, command in (("back", "saveBack"), ("select", "saveSelect"), ("save", "saveSave"),
                            ("overwrite", "saveOverwrite"), ("newer", "saveNewer"), ("older", "saveOlder"),
                            ("menuResume", "menuResume")):
        doc.session(action, command)
    doc.actions["rename"] = {"input": "string", "operation": "ui.state.set",
                             "arguments": {"key": "save.name", "value": {"input": "value"}, "event": "nameEntered"}}
    doc.actions["editName"] = {"operation": "ui.numberDrafts.focus", "arguments": {}}
    doc.events["nameEntered"] = [{"op": "action", "action": "save"}]
    doc.events["saveRequested"] = [
        {"op": "if", "condition": _s("ui.numberDraftsPending"),
         "then": [{"op": "action", "action": "editName"}], "else": [{"op": "action", "action": "save"}]}
    ]
    doc.events["onBack"] = [{"op": "action", "action": "back"}]
    doc.events["onMenuButton"] = [{"op": "action", "action": "menuResume"}]

    sizes = Sizes(None)
    tl = doc.timelines.items

    # Save name input + primary Save Game button at the top for thumb reach.
    with touch_geometry():
        field = text_row(doc, "save-name", "#str_200925", ROW_W_DP, 130.0, "save.name", "nameEntered",
                         NAME_BYTES, ROW_H_DP, allow_empty=False)
        doc.actions.pop(field["control"]["action"], None)
        field["control"]["action"] = "rename"
        field["properties"].update({"width": length(100, "%"), "margin-bottom": length(10)})
    save_btn = button(sizes, tl, "save_go", "#str_200003", {"event": "saveRequested"}, theme=theme, primary=True, margin_bottom=0)
    doc.bind("save_go.enabled", "save_go", "enabled", _or(_ne(_s("save.name"), ""), _s("ui.numberDraftsPending")))
    entry_card = touch_card("save-entry-card", theme, [field, save_btn], margin_bottom=10)

    toolbar = _save_browser_toolbar(doc, "save", theme)
    rows = _touch_save_rows(doc, "save", theme, [{"op": "call", "event": "saveRequested"}])

    filtered = _ne(_s("browser.filter"), 0)
    e_head = label("save-empty-heading", "#str_231100", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font(theme.face), "font-size": length(18), "line-height": length(24),
        "color": colour(list(theme.text)), "margin-bottom": length(6),
    })
    e_text = label("save-empty-text", "#str_231101", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font("lowpixel"), "font-size": length(15), "line-height": length(21),
        "color": colour(list(theme.text_dim)), "white-space": keyword("normal"), "margin-bottom": length(10),
    })
    doc.bind("save-empty-heading.text", "save-empty-heading", "text", _sel(filtered, "#str_231423", "#str_231100"))
    doc.bind("save-empty-text.text", "save-empty-text", "text", _sel(filtered, "#str_231424", "#str_231101"))
    e_clr = button(sizes, tl, "save-empty-clear", "#str_231422", {"action": "clearFilters"}, theme=theme, primary=True, margin_bottom=0)
    e_clr["properties"]["display"] = keyword("none")
    doc.bind("save-empty-clear.display", "save-empty-clear", "display", _sel(filtered, "block", "none"))
    empty = touch_card("save-empty", theme, [e_head, e_text, e_clr], display="none")
    doc.bind("save-empty.display", "save-empty", "display", _sel(_eq(_s("save.count"), 0), "block", "none"))

    target_lbl = _bound_label(doc, "overwriteModal-target", "save.target", face="lowpixel", size=16, line=22,
                              tint=rgb(theme.hot), margin_bottom=14)
    overwrite = touch_modal(doc, "overwriteModal", "#str_200252", body_key="#str_200253",
                            extra_contents=[target_lbl], yes_key="#str_200003", yes_event="overwriteConfirmed",
                            no_key="#str_200168", theme=theme)
    doc.events["overwriteConfirmed"] = [{"op": "call", "event": "overwriteModalHide"}, {"op": "action", "action": "overwrite"}]
    notice = touch_modal(doc, "noticeModal", "#str_200266", body_state="save.notice",
                         close_only=True, no_key="#str_200923", theme=theme)

    doc.events["onActivate"] = [{"op": "focus", "control": "save-name"}]
    doc.events["pagedOlder"] = [{"op": "focus", "control": "row-0"}]
    doc.events["pagedNewer"] = [{"op": "focus", "control": f"row-{ROWS - 1}"}]

    header = touch_header(doc, "save_back", "#str_200003", back_event="onBack", theme=theme)
    return _page_shell(doc, "save", theme, header, [entry_card, toolbar, empty, *rows], overlays=[overwrite, notice])


# --------------------------------------------------------------- 5. Chapters

def touch_chapters() -> dict:
    """Dedicated 1:1 physical-dp Chapters screen."""
    from retained_menu_levels import CHAPTER_ROWS
    theme = MARINE_THEME
    doc = Document("openq4.campaign-chapters")
    doc.state.update({
        "chapter.count": {"type": "number", "initial": 0},
        "chapter.first": {"type": "number", "initial": 0},
        "chapter.selected": {"type": "number", "initial": -1},
        "chapter.pick": {"type": "number", "initial": -1},
        "chapter.open": {"type": "boolean", "initial": False},
        "chapter.shot": {"type": "string", "initial": ""},
        "chapter.name": {"type": "string", "initial": ""},
        "chapter.detail": {"type": "string", "initial": ""},
    })
    doc.session("back", "campaignChaptersBack")
    doc.session("select", "campaignChapterSelect")
    doc.session("chapterStart", "campaignChapterStart")
    doc.events["onBack"] = [{"op": "action", "action": "back"}]
    doc.timelines.add("detailLeave", 150, [track("chapters-panel", "opacity", [(0, number(1)), (150, number(0))])])
    doc.events["detailLeave"] = [{"op": "playTimeline", "timeline": "detailLeave"}]
    doc.events["onActivate"] = [
        {"op": "focus", "control": "row-0"},
        *[{"op": "if", "condition": _eq(_s("chapter.selected"), i), "then": [{"op": "focus", "control": f"row-{i}"}]}
          for i in range(1, CHAPTER_ROWS)],
    ]

    sizes = Sizes(None)
    tl = doc.timelines.items
    shot = picture("chapter-shot", "", {
        "position": keyword("relative"), "display": keyword("block"),
        "width": length(116), "height": length(87), "margin-right": length(12), "flex-shrink": number(0),
        "background-color": colour([0, 0, 0, 0.6]),
    }, fit="fill")
    doc.bind("chapter-shot.image", "chapter-shot", "image", _s("chapter.shot"))
    cname = _bound_label(doc, "chapter-name", "chapter.name", face="marine", size=16, line=21, tint=list(theme.text), margin_bottom=4)
    cdet = _bound_label(doc, "chapter-detail", "chapter.detail", size=13, line=18, tint=list(theme.text_dim), margin_bottom=0)
    cmeta = group("chapter-meta", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("column"),
                                   "flex-grow": number(1), "flex-shrink": number(1), "min-width": length(0)}, [cname, cdet])
    ctop = group("chapter-top", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                 "align-items": keyword("center"), "width": length(100, "%"), "margin-bottom": length(10)}, [shot, cmeta])
    start_btn = button(sizes, tl, "chapter_start", "#str_231289", {"action": "chapterStart"}, theme=theme, primary=True, margin_bottom=0)
    doc.bind("chapter_start.enabled", "chapter_start", "enabled", _s("chapter.open"))
    preview = touch_card("chapter-preview", theme, [ctop, start_btn], margin_bottom=12)

    rows = []
    for i in range(CHAPTER_ROWS):
        ident, key = f"row-{i}", f"chapter.row{i}"
        doc.state[f"{key}.name"] = {"type": "string", "initial": ""}
        doc.state[f"{key}.location"] = {"type": "string", "initial": ""}
        doc.state[f"{key}.open"] = {"type": "boolean", "initial": False}
        doc.state[f"{key}.saved"] = {"type": "boolean", "initial": False}
        idx_expr = {"op": "+", "args": [_s("chapter.first"), i]}
        ev = f"chapterRow{i}"
        doc.events[ev] = [
            {"op": "if", "condition": _eq(_s("chapter.selected"), idx_expr),
             "then": [{"op": "action", "action": "chapterStart"}],
             "else": [{"op": "setState", "values": {"chapter.pick": i}}, {"op": "action", "action": "select"}]}
        ]
        n_lbl = _bound_label(doc, f"{ident}-name", f"{key}.name", size=15, line=20, tint=list(theme.text), nowrap=True, margin_bottom=2)
        s_lbl = _bound_label(doc, f"{ident}-location", f"{key}.location", size=12, line=16, tint=list(theme.text_dim), nowrap=True, margin_bottom=0)
        left_col = group(f"{ident}-txt", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("column"),
                                          "flex-grow": number(1), "flex-shrink": number(1), "min-width": length(0)}, [n_lbl, s_lbl])
        lock = vector(f"{ident}-lock", {"position": keyword("relative"), "display": keyword("none"),
                                        "width": length(14), "height": length(16), "margin-left": length(8), "flex-shrink": number(0)}, [
            path("shackle", [(3.5, 8), (3.5, 4), (5.5, 1.5), (8.5, 1.5), (10.5, 4), (10.5, 8)], closed=False,
                 stroke=stroke(solid(rgb(OLIVE, 0.85)), 1.6)),
            path("body", [(1.5, 7.5), (12.5, 7.5), (12.5, 15), (1.5, 15)], fill=solid(rgb(OLIVE, 0.85)))])
        saved = vector(f"{ident}-saved", {"position": keyword("relative"), "display": keyword("none"),
                                          "width": length(14), "height": length(14), "margin-left": length(8), "flex-shrink": number(0)}, [
            path("body", [(1, 1), (10, 1), (13, 4), (13, 13), (1, 13)], stroke=stroke(solid(rgb(theme.rail_bright, 0.9)), 1.5)),
            path("lbl", [(4, 8), (10, 8), (10, 13), (4, 13)], fill=solid(rgb(theme.rail_bright, 0.9)))])
        doc.bind(f"{ident}-lock.display", f"{ident}-lock", "display", _sel(_s(f"{key}.open"), "none", "block"))
        doc.bind(f"{ident}-saved.display", f"{ident}-saved", "display", _sel(_s(f"{key}.saved"), "block", "none"))
        row_flex = group(f"{ident}-row", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                          "align-items": keyword("center"), "width": length(100, "%"), "pointer-events": keyword("none")},
                         [left_col, lock, saved])
        card = touch_list_card(doc, ident, PLACEHOLDER, {"event": ev}, [row_flex], theme=theme,
                               selected=_eq(_s("chapter.selected"), idx_expr), min_h=54)
        doc.bind(f"{ident}.display", ident, "display", _sel({"op": "<", "args": [idx_expr, _s("chapter.count")]}, "block", "none"))
        doc.bind(f"{ident}.enabled", ident, "enabled", _s(f"{key}.open"))
        doc.bind(f"{ident}.opacity", ident, "opacity", _sel(_s(f"{key}.open"), 1, 0.48))
        rows.append(card)

    header = touch_header(doc, "chapter_back", "#str_231280", back_event="onBack", theme=theme)
    return _page_shell(doc, "chapters", theme, header, [preview, *rows])


# ------------------------------------------------------------------ 6. Arena

def touch_arena() -> dict:
    """Dedicated 1:1 physical-dp Arena Campaign screen: tier selector strip,
    match ladder, tier briefing, match detail card with difficulty stepper &
    START MATCH, progress bar, launch entrance, result ledger and reset modal."""
    from retained_arena import (
        BOSS, INFO, MATCH_KEYS, MATCHES, OPEN, TIER_KEYS, TIERS,
        focus_chosen, focus_page, published_states,
    )
    theme = MARINE_THEME
    doc = Document("openq4.arena")
    published_states(doc)
    doc.state["arena.launch"] = {"type": "boolean", "initial": False}
    doc.state["result.ready"] = {"type": "boolean", "initial": False}
    for verb, cmd in (("back", "arenaBack"), ("start", "arenaStart"), ("easier", "arenaEasier"),
                      ("harder", "arenaHarder"), ("reset", "arenaReset"), ("resetConfirm", "arenaResetConfirm"),
                      ("resetCancel", "arenaResetCancel"), ("retry", "arenaRetry"), ("dismiss", "arenaDismiss")):
        doc.session(verb, cmd)
    doc.events["onBack"] = [{"op": "if", "condition": OPEN, "then": [{"op": "action", "action": "back"}]}]
    doc.events["onActivate"] = focus_page()

    sizes = Sizes(None)
    tl = doc.timelines.items

    # Tier chips
    tier_chips = []
    for index, key in enumerate(TIER_KEYS):
        doc.session(f"tier{index}", f"arenaTier{index}")
        ev = f"tierPick{index}"
        doc.events[ev] = [
            {"op": "if", "condition": _s(f"arena_tier{index}_selected"),
             "then": focus_chosen("match", MATCHES),
             "else": [{"op": "action", "action": f"tier{index}"}]}
        ]
        chip = touch_chip(doc, f"tier-{index}", key, {"event": ev}, theme=theme,
                          active=_s(f"arena_tier{index}_selected"))
        doc.bind(f"tier-{index}.enabled", f"tier-{index}", "enabled", _and(_not(_s(f"arena_tier{index}_locked")), OPEN))
        doc.bind(f"tier-{index}.opacity", f"tier-{index}", "opacity", _sel(_s(f"arena_tier{index}_locked"), 0.42, 1))
        tier_chips.append(chip)
    tier_strip = group("arena-tiers", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-bottom": length(8),
    }, tier_chips)

    # Match ladder cards
    match_cards = []
    for index, key in enumerate(MATCH_KEYS):
        doc.session(f"match{index}", f"arenaMatch{index}")
        ev = f"matchPick{index}"
        doc.events[ev] = [
            {"op": "if", "condition": _s(f"arena_match{index}_selected"),
             "then": [{"op": "if", "condition": _s("arena_canStart"), "then": [{"op": "action", "action": "start"}]}],
             "else": [{"op": "action", "action": f"match{index}"}]}
        ]
        locked = _s(f"arena_match{index}_locked")
        selected = _s(f"arena_match{index}_selected")
        completed = _s(f"arena_match{index}_completed")
        boss = index == BOSS
        title = label(f"match-{index}-title", key, {
            "position": keyword("relative"), "display": keyword("block"),
            "font-family": font(theme.face), "font-size": length(17 if boss else 15), "line-height": length(21),
            "color": colour(rgb(ORANGE) if boss else list(theme.text)), "margin-bottom": length(2),
            "pointer-events": keyword("none"),
        })
        st = _bound_label(doc, f"match-{index}-status", f"arena_match{index}_status",
                          size=12, line=16, tint=list(theme.text_dim), nowrap=True, margin_bottom=0)
        txt = group(f"match-{index}-txt", {"position": keyword("relative"), "display": keyword("flex"),
                                           "flex-direction": keyword("column"), "flex-grow": number(1), "min-width": length(0)},
                    [title, st])
        done_ic = vector(f"match-{index}-check", {"position": keyword("relative"), "display": keyword("none"),
                                                  "width": length(14), "height": length(14), "margin-left": length(8)}, [
            path("c", [(1, 7), (5, 11), (13, 2)], closed=False, stroke=stroke(solid(rgb(DONE)), 2.2))])
        lock_ic = vector(f"match-{index}-lock", {"position": keyword("relative"), "display": keyword("none"),
                                                 "width": length(14), "height": length(16), "margin-left": length(8)}, [
            path("s", [(3.5, 8), (3.5, 4), (5.5, 1.5), (8.5, 1.5), (10.5, 4), (10.5, 8)], closed=False,
                 stroke=stroke(solid([0.78, 0.8, 0.7, 0.85]), 1.6)),
            path("b", [(1.5, 7.5), (12.5, 7.5), (12.5, 15), (1.5, 15)], fill=solid([0.78, 0.8, 0.7, 0.85]))])
        doc.bind(f"match-{index}-check.display", f"match-{index}-check", "display", _sel(_and(completed, _not(locked)), "block", "none"))
        doc.bind(f"match-{index}-lock.display", f"match-{index}-lock", "display", _sel(locked, "block", "none"))
        row_box = group(f"match-{index}-row", {"position": keyword("relative"), "display": keyword("flex"),
                                               "flex-direction": keyword("row"), "align-items": keyword("center"),
                                               "width": length(100, "%"), "pointer-events": keyword("none")}, [txt, done_ic, lock_ic])
        card = touch_list_card(doc, f"match-{index}", key, {"event": ev}, [row_box],
                               theme=theme, selected=selected, min_h=58 if boss else 52, display="block")
        doc.bind(f"match-{index}.enabled", f"match-{index}", "enabled", _and(_not(locked), OPEN))
        doc.bind(f"match-{index}.opacity", f"match-{index}", "opacity", _sel(locked, 0.45, 1))
        match_cards.append(card)

    # Selected match detail card
    shot = picture("arena-shot", "", {
        "position": keyword("relative"), "display": keyword("block"),
        "width": length(100, "%"), "height": length(148), "margin-bottom": length(8),
        "background-color": colour([0, 0, 0, 0.6]),
    }, fit="cover")
    doc.bind("arena-shot.image", "arena-shot", "image", _s("arena_levelshot"))
    best_line = _bound_label(doc, "arena-best", "arena_selectedBest", size=13, line=18, tint=[0.95, 0.72, 0.25, 1], margin_bottom=6)
    best_line["properties"]["display"] = keyword("none")
    doc.bind("arena-best.display", "arena-best", "display", _sel(_s("arena_selectedBestVisible"), "block", "none"))
    m_title = _bound_label(doc, "arena-match-title", "arena_selectedTitle", face="marine", size=17, line=22, tint=[0.98, 0.94, 0.8, 1], margin_bottom=4)
    m_desc = _bound_label(doc, "arena-match-desc", "arena_selectedDescription", size=13, line=18, tint=list(theme.text_dim), margin_bottom=8)
    info_rows = [_kv_row(doc, f"arena-{ident}", key, state, theme) for ident, key, state, _top, _lines in INFO]
    diff_row = _stepper_row(doc, "arena_diff", "#str_42009", _s("arena_difficultyName"), "easier", "harder", theme=theme,
                            prev_enabled=_and({"op": ">", "args": [_s("arena_difficulty"), 1]}, OPEN),
                            next_enabled=_and({"op": "<", "args": [_s("arena_difficulty"), 5]}, OPEN))
    start_btn = button(sizes, tl, "arena_start", "#str_42010", {"action": "start"}, theme=theme, primary=True, margin_bottom=0)
    doc.bind("arena_start.enabled", "arena_start", "enabled", _and(_s("arena_canStart"), OPEN))
    detail_card = touch_card("arena-detail", theme, [shot, best_line, m_title, m_desc, *info_rows, diff_row, start_btn], margin_bottom=10)

    # Briefing + campaign progress card
    b_name = _bound_label(doc, "arena-tier-name", "arena_selectedTierName", face="marine", size=15, line=20, tint=list(theme.text), margin_bottom=3)
    b_desc = _bound_label(doc, "arena-tier-desc", "arena_selectedTierDescription", size=13, line=18, tint=list(theme.text_dim), margin_bottom=8)
    prog_lbl = _bound_label(doc, "arena-progress", "arena_progress", size=14, line=18, tint=rgb(VALUE), margin_bottom=4)
    prog_fill = group("arena-progress-fill", {
        "position": keyword("relative"), "display": keyword("block"), "height": length(6), "width": length(0, "%"),
        "background-color": colour(rgb(VALUE, 0.92)),
    })
    doc.bind("arena-progress-fill.width", "arena-progress-fill", "width",
             {"op": "*", "args": [{"op": "clamp", "args": [_s("arenaCampaignProgress"), 0, 20]}, 5]})
    prog_track = group("arena-progress-track", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"), "height": length(6),
        "background-color": colour([1, 1, 1, 0.14]), "margin-bottom": length(10),
    }, [prog_fill])
    complete_lbl = label("arena-complete", "#str_42026", {
        "position": keyword("relative"), "display": keyword("none"), "font-family": font("lowpixel"),
        "font-size": length(13), "line-height": length(18), "color": colour(rgb(DONE)), "margin-bottom": length(8),
    })
    doc.bind("arena-complete.display", "arena-complete", "display", _sel(_s("arena_campaignComplete"), "block", "none"))
    reset_btn = button(sizes, tl, "arena_reset", "#str_42011", {"action": "reset"}, theme=theme, margin_bottom=0)
    doc.bind("arena_reset.enabled", "arena_reset", "enabled", _and(_s("arena_canReset"), OPEN))
    prog_card = touch_card("arena-briefing", theme, [b_name, b_desc, prog_lbl, prog_track, complete_lbl, reset_btn], margin_bottom=0)

    # Launch entrance overlay
    l_kicker = label("launch-kicker", "#str_42079", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font("lowpixel"), "font-size": length(15), "line-height": length(20),
        "color": colour([0.95, 0.72, 0.25, 1]), "text-align": keyword("center"), "margin-bottom": length(8),
    })
    l_title = _bound_label(doc, "launch-title", "arena_selectedTitle", face="marine", size=22, line=28,
                           tint=[1, 0.96, 0.82, 1], align="center", margin_bottom=8)
    l_type = _bound_label(doc, "launch-gametype", "arena_selectedGameType", size=15, line=20,
                          tint=[0.86, 0.9, 0.76, 1], align="center", margin_bottom=4)
    l_map = _bound_label(doc, "launch-map", "arena_selectedMap", size=14, line=18,
                         tint=[0.63, 0.69, 0.52, 1], align="center", margin_bottom=10)
    l_ready = label("launch-ready", "#str_42086", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font("lowpixel"), "font-size": length(14), "line-height": length(18),
        "color": colour(rgb(ORANGE)), "text-align": keyword("center"),
    })
    launch_card = touch_card("launch-card", theme, [l_kicker, l_title, l_type, l_map, l_ready], max_width=440, margin_bottom=0)
    launch_card["properties"].update({"margin-left": keyword("auto"), "margin-right": keyword("auto"), "opacity": number(1)})
    launch_layer = group("launch", {
        **FULL, "display": keyword("none"), "flex-direction": keyword("column"), "justify-content": keyword("center"),
        "background-color": colour([0, 0, 0, 0.85]), "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP),
        "box-sizing": keyword("border-box"), "pointer-events": keyword("none"),
    }, [launch_card])
    doc.bind("launch.display", "launch", "display", _sel(_s("arena.launch"), "flex", "none"))
    doc.timelines.add("launch", 1260, [
        track("launch-card", "opacity", [(0, number(0)), (1, number(0)), (320, number(1)), (800, number(1)), (1200, number(0)), (1260, number(0))]),
    ])
    doc.events["arenaMatchLaunch"] = [{"op": "setState", "values": {"arena.launch": True}}, {"op": "playTimeline", "timeline": "launch"}]

    # Result modal + Reset modal
    r_title = _bound_label(doc, "result-title", "arena_resultTitle", face="marine", size=22, line=28,
                           tint=[0.98, 0.95, 0.82, 1], align="center", margin_bottom=4)
    r_match = _bound_label(doc, "result-match", "arena_resultMatchName", size=15, line=20,
                           tint=list(theme.text_dim), align="center", margin_bottom=8)
    r_msg = _bound_label(doc, "result-message", "arena_resultMessage", size=14, line=20,
                         tint=list(theme.text), align="center", margin_bottom=10)
    r_score = _kv_row(doc, "result-score", "#str_42018", "arena_resultScore", theme, val_color=rgb(VALUE))
    doc.bind("result-score.display", "result-score", "display", _sel(_s("arena_resultHasScore"), "flex", "none"))
    r_unlock = _kv_row(doc, "result-unlock", "#str_42019", "arena_resultUnlock", theme, val_color=rgb(DONE))
    doc.bind("result-unlock.display", "result-unlock", "display", _sel(_s("arena_resultHasUnlock"), "flex", "none"))
    r_awards = _kv_row(doc, "result-awards", "#str_42154", "arena_resultAwardLine", theme, val_color=[0.95, 0.87, 0.6, 1])
    doc.bind("result-awards.display", "result-awards", "display",
             _sel(_and(_s("arena_resultHasAwards"), _not(_s("arena_resultUnlockedCampaign"))), "flex", "none"))
    result_modal = touch_modal(doc, "resultModal", "#str_42080", extra_contents=[r_title, r_match, r_msg, r_score, r_unlock, r_awards],
                               yes_key="#str_42033", yes_event="resultRetry", no_key="#str_42034", no_event="resultDismiss",
                               initial="resultModal_no", theme=theme)
    res = _s("arena_result")
    won, lost, drew, aborted = (_eq(res, v) for v in (1, 2, 4, 3))
    can_retry = _s("arena_resultCanRetry")
    doc.bind("resultModal_yes.display", "resultModal_yes", "display",
             _sel(_and(can_retry, _or(won, _or(lost, _or(drew, aborted)))), "block", "none"))
    doc.bind("resultModal_yes-label.text", "resultModal_yes-label", "text", _sel(_or(lost, aborted), "#str_42033", "#str_42076"))
    doc.bind("resultModal_no-label.text", "resultModal_no-label", "text",
             _sel(_and(aborted, _not(can_retry)), "#str_42025",
                  _sel(_and(won, _not(_s("arena_campaignComplete"))), "#str_42032", "#str_42034")))
    doc.events["resultRetry"] = [{"op": "call", "event": "resultModalHide"}, {"op": "action", "action": "retry"}]
    doc.events["resultDismiss"] = [{"op": "call", "event": "resultModalHide"}, {"op": "action", "action": "dismiss"}]
    doc.events["arenaResultReveal"] = [{"op": "setState", "values": {"result.ready": True}}, {"op": "call", "event": "resultModalShow"}]

    reset_modal = touch_modal(doc, "resetModal", "#str_42011", body_key="#str_42073",
                              yes_key="#str_42075", yes_event="resetConfirmed",
                              no_key="#str_42074", no_event="resetCancelled", theme=theme)
    doc.events["resetConfirmed"] = [{"op": "call", "event": "resetModalHide"}, {"op": "action", "action": "resetConfirm"}]
    doc.events["resetCancelled"] = [{"op": "call", "event": "resetModalHide"}, {"op": "action", "action": "resetCancel"}]
    doc.events["arenaResetReveal"] = [{"op": "call", "event": "resetModalShow"}]

    header = touch_header(doc, "arena_back", "#str_42002", back_event="onBack", theme=theme)
    return _page_shell(doc, "arena", theme, header, [tier_strip, *match_cards, detail_card, prog_card],
                       overlays=[launch_layer, result_modal, reset_modal])


# ------------------------------------------------------------------ 7. Demos

def touch_demos() -> dict:
    """Dedicated 1:1 physical-dp Demos library screen."""
    from retained_demos import ROWS, TAGS, TITLE
    theme = MARINE_THEME
    doc = Document("openq4.demos")
    doc.state.update({
        "demos.count": {"type": "number", "initial": 0},
        "demos.first": {"type": "number", "initial": 0},
        "demos.selected": {"type": "number", "initial": -1},
        "demos.pick": {"type": "number", "initial": -1},
        "demos.filter": {"type": "number", "initial": 0},
        "demos.shot": {"type": "string", "initial": ""},
        "demos.kind": {"type": "string", "initial": ""},
        "demos.status": {"type": "string", "initial": ""},
        "demos.detail": {"type": "string", "initial": ""},
        "demos.playable": {"type": "boolean", "initial": False},
        "demos.canPlay": {"type": "boolean", "initial": False},
        "demos.canDelete": {"type": "boolean", "initial": False},
        "demos.error": {"type": "string", "initial": ""},
        "demos.confirm": {"type": "string", "initial": ""},
    })
    for action, command in (("back", "demosBack"), ("select", "demosSelect"), ("play", "demosPlay"),
                            ("delete", "demosDelete"), ("refresh", "demosRefresh"), ("filter", "demosFilter"),
                            ("newer", "demosNewer"), ("older", "demosOlder")):
        doc.session(action, command)
    doc.events["onBack"] = [{"op": "action", "action": "back"}]
    doc.events["clearDemoFilter"] = [{"op": "setState", "values": {"demos.filter": 0}}, {"op": "action", "action": "filter"}]
    doc.events["onActivate"] = [
        {"op": "focus", "control": "demo_refresh"},
        {"op": "if", "condition": {"op": ">", "args": [_s("demos.count"), 0]}, "then": [{"op": "focus", "control": "row-0"}]},
    ]
    doc.events["pagedOlder"] = [{"op": "focus", "control": "row-0"}]
    doc.events["pagedNewer"] = [{"op": "focus", "control": f"row-{ROWS - 1}"}]

    sizes = Sizes(None)
    tl = doc.timelines.items

    # Filter chip strip
    chips = []
    for index, (ident, key) in enumerate(TAGS, start=1):
        chosen = _eq(_s("demos.filter"), index)
        ev = f"filterTag{index}"
        doc.events[ev] = [
            {"op": "setState", "values": {"demos.filter": _sel(chosen, 0, index)}},
            {"op": "action", "action": "filter"},
        ]
        chips.append(touch_chip(doc, ident, key, {"event": ev}, theme=theme, active=chosen))
    chips.append(touch_chip(doc, "demo_refresh", "#str_231536", {"action": "refresh"}, theme=theme))
    filter_bar = group("demo-filters", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-bottom": length(8),
    }, chips)

    # Preview card
    shot = picture("demo-shot", "", {
        "position": keyword("relative"), "display": keyword("block"),
        "width": length(116), "height": length(87), "margin-right": length(12), "flex-shrink": number(0),
        "background-color": colour([0, 0, 0, 0.6]),
    }, fit="fill")
    doc.bind("demo-shot.image", "demo-shot", "image", _s("demos.shot"))
    dkind = _bound_label(doc, "demo-kind", "demos.kind", size=14, line=18, tint=list(theme.text), margin_bottom=2)
    dstat = _bound_label(doc, "demo-status", "demos.status", size=14, line=18, tint=list(theme.text), margin_bottom=2)
    doc.bind("demo-status.color", "demo-status", "color",
             [_sel(_s("demos.playable"), 1, 0.8941), _sel(_s("demos.playable"), 1, 0.4275),
              _sel(_s("demos.playable"), 1, 0.3373), 0.9])
    ddet = _bound_label(doc, "demo-detail", "demos.detail", size=13, line=17, tint=list(theme.text_dim), margin_bottom=0)
    dmeta = group("demo-meta", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("column"),
                                "flex-grow": number(1), "flex-shrink": number(1), "min-width": length(0)}, [dkind, dstat, ddet])
    dtop = group("demo-top", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                              "align-items": keyword("center"), "width": length(100, "%"), "margin-bottom": length(10)}, [shot, dmeta])
    derr = _bound_label(doc, "demo-error-text", "demos.error", size=14, line=18, tint=rgb(ERROR), margin_bottom=8)
    derr["properties"]["display"] = keyword("none")
    doc.bind("demo-error-text.display", "demo-error-text", "display", _sel(_ne(_s("demos.error"), ""), "block", "none"))
    play_btn = button(sizes, tl, "demo_play", "#str_231523", {"action": "play"}, theme=theme, primary=True, margin_bottom=0)
    del_btn = button(sizes, tl, "demo_delete", "#str_231521", {"event": "deleteModalShow"}, theme=theme, margin_bottom=0)
    play_btn["properties"].update({"flex-grow": number(1), "min-width": length(136), "margin-right": length(8)})
    del_btn["properties"].update({"flex-grow": number(1), "min-width": length(136)})
    doc.bind("demo_play.enabled", "demo_play", "enabled", _s("demos.canPlay"))
    doc.bind("demo_delete.enabled", "demo_delete", "enabled", _s("demos.canDelete"))
    dacts = group("demo-actions", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                   "flex-wrap": keyword("wrap"), "row-gap": length(8), "width": length(100, "%")}, [play_btn, del_btn])
    preview = touch_card("demo-preview", theme, [dtop, derr, dacts], margin_bottom=10)
    doc.bind("demo-preview.display", "demo-preview", "display", _sel({"op": ">", "args": [_s("demos.count"), 0]}, "block", "none"))

    # Empty state
    e_head = label("demo-empty-heading", "#str_231114", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font(theme.face), "font-size": length(18), "line-height": length(24),
        "color": colour(list(theme.text)), "margin-bottom": length(6),
    })
    e_text = label("demo-empty-text", "#str_231115", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font("lowpixel"), "font-size": length(15), "line-height": length(20),
        "color": colour(list(theme.text_dim)), "white-space": keyword("normal"), "margin-bottom": length(10),
    })
    doc.bind("demo-empty-text.text", "demo-empty-text", "text", _sel(_eq(_s("demos.filter"), 0), "#str_231115", "#str_231118"))
    e_clr = button(sizes, tl, "demo_emptyclear", "#str_231422", {"event": "clearDemoFilter"}, theme=theme, primary=True, margin_bottom=0)
    e_clr["properties"]["display"] = keyword("none")
    doc.bind("demo_emptyclear.display", "demo_emptyclear", "display", _sel(_ne(_s("demos.filter"), 0), "block", "none"))
    empty = touch_card("demo-empty", theme, [e_head, e_text, e_clr], display="none")
    doc.bind("demo-empty.display", "demo-empty", "display", _sel(_eq(_s("demos.count"), 0), "block", "none"))

    # Demo rows
    newer = button(sizes, tl, "page-newer", "#str_231116", {"action": "newer"}, theme=theme, font_size=14, pad_y=12)
    newer["properties"]["display"] = keyword("none")
    doc.bind("page-newer.display", "page-newer", "display", _sel({"op": ">", "args": [_s("demos.first"), 0]}, "block", "none"))
    rows = []
    for index in range(ROWS):
        ident, key = f"row-{index}", f"demos.row{index}"
        for col in ("name", "map", "date", "length"):
            doc.state[f"{key}.{col}"] = {"type": "string", "initial": ""}
        demo_idx = {"op": "+", "args": [_s("demos.first"), index]}
        ev = f"demosRow{index}"
        doc.events[ev] = [
            {"op": "if", "condition": _eq(_s("demos.selected"), demo_idx),
             "then": [{"op": "if", "condition": _s("demos.canPlay"), "then": [{"op": "action", "action": "play"}]}],
             "else": [{"op": "setState", "values": {"demos.pick": index}}, {"op": "action", "action": "select"}]}
        ]
        r_name = _bound_label(doc, f"{ident}-name", f"{key}.name", size=15, line=20, tint=list(theme.text), nowrap=True, margin_bottom=2)
        sub = group(f"{ident}-sub", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                     "justify-content": keyword("space-between"), "width": length(100, "%"), "pointer-events": keyword("none")}, [
            _bound_label(doc, f"{ident}-map", f"{key}.map", size=12, line=16, tint=list(theme.text_dim), nowrap=True, margin_bottom=0),
            _bound_label(doc, f"{ident}-length", f"{key}.length", size=12, line=16, tint=rgb(VALUE), nowrap=True, margin_bottom=0, align="right"),
        ])
        sub["children"][0]["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0), "margin-right": length(8)})
        sub["children"][1]["properties"].update({"width": keyword("auto"), "flex-shrink": number(0)})
        card = touch_list_card(doc, ident, PLACEHOLDER, {"event": ev}, [r_name, sub], theme=theme,
                               selected=_eq(_s("demos.selected"), demo_idx), min_h=56)
        doc.bind(f"{ident}.display", ident, "display", _sel({"op": "<", "args": [demo_idx, _s("demos.count")]}, "block", "none"))
        rows.append(card)
    older = button(sizes, tl, "page-older", "#str_231117", {"action": "older"}, theme=theme, font_size=14, pad_y=12)
    older["properties"]["display"] = keyword("none")
    doc.bind("page-older.display", "page-older", "display",
             _sel({"op": "<", "args": [{"op": "+", "args": [_s("demos.first"), ROWS]}, _s("demos.count")]}, "block", "none"))

    modal = touch_modal(doc, "deleteModal", "#str_41556", body_state="demos.confirm",
                        yes_key="#str_231521", yes_event="deleteConfirmed", no_key="#str_200168", theme=theme)
    doc.events["deleteConfirmed"] = [{"op": "call", "event": "deleteModalHide"}, {"op": "action", "action": "delete"}]

    header = touch_header(doc, "demo_back", TITLE, back_event="onBack", theme=theme)
    return _page_shell(doc, "demo", theme, header, [filter_bar, preview, empty, newer, *rows, older], overlays=[modal])


# ----------------------------------------------------------- 8. Join Game

def touch_joingame() -> dict:
    """Dedicated 1:1 physical-dp Join Game (Server Browser) screen: source &
    filter chips, mod & game-type steppers, sort chips, scan progress bar,
    68 dp multi-line server cards with network quality bars & badges, sticky
    action footer and touch Join IP / Find Player entry dialogs."""
    from retained_create_server import text_row
    from retained_join_game import (
        ADDRESS_BYTES, BAR_UNLIT, FAVORITE_KEYS, FILTER_ALL_TYPES, FILTER_TAGS,
        FIND_BYTES, GAMETYPE_SPIN, JOIN_ROWS, MOD_SPIN, QUALITY_COLORS,
        SPECTATE_KEY, TAG_KEYS, symbol,
    )
    from retained_touch import touch_geometry

    theme = MARINE_THEME
    doc = Document("openq4.joingame")
    for verb in ("back", "joinPick", "joinServer", "joinSpectate", "joinFavorite", "joinClearSort",
                 "joinClearFilters", "joinRefresh", "joinNewList", "joinSortNext",
                 "serversNewer", "serversOlder", "joinConnect", "joinSearch", "joinSearchClear",
                 "joinSortName", "joinSortPing", "joinSortPlayers", "joinSortGameType", "joinSortMap"):
        cmd = {"back": "joinBack", "serversNewer": "joinNewer", "serversOlder": "joinOlder"}.get(verb, verb)
        doc.session(verb, cmd)
    for _id, _k, verb, _lan in TAG_KEYS:
        doc.session(verb, verb)
    for _left, verb, _name in MOD_SPIN:
        doc.session(verb, verb)
    for verb in GAMETYPE_SPIN:
        doc.session(verb, verb)
    for _id, _k, verb, _st in FILTER_TAGS:
        doc.session(verb, verb)

    doc.state.update({
        "join.count": {"type": "number", "initial": 0},
        "join.listed": {"type": "number", "initial": 0},
        "join.first": {"type": "number", "initial": 0},
        "join.selected": {"type": "number", "initial": -1},
        "join.pick": {"type": "number", "initial": -1},
        "join.sort": {"type": "number", "initial": 0},
        "join.ascending": {"type": "boolean", "initial": True},
        "join.lan": {"type": "boolean", "initial": False},
        "join.scanning": {"type": "boolean", "initial": False},
        "join.status": {"type": "string", "initial": ""},
        "join.progress": {"type": "number", "initial": 0},
        "join.notice": {"type": "string", "initial": ""},
        "join.mod": {"type": "string", "initial": ""},
        "join.gameType": {"type": "number", "initial": 0},
        "join.gameTypeName": {"type": "string", "initial": ""},
        "join.shot": {"type": "string", "initial": ""},
        "join.favorite": {"type": "boolean", "initial": False},
        "join.address": {"type": "string", "initial": ""},
        "join.addressError": {"type": "string", "initial": ""},
        "join.clientip": {"type": "string", "initial": ""},
        "join.find": {"type": "string", "initial": ""},
        "join.search": {"type": "string", "initial": ""},
        **{st: {"type": "boolean", "initial": False} for _id, _k, _v, st in FILTER_TAGS},
    })
    doc.events["onBack"] = [{"op": "action", "action": "back"}]
    doc.events["joinRowsReveal"] = []
    for row in range(JOIN_ROWS):
        doc.events[f"joinFocus{row}"] = [{"op": "focus", "control": f"server-{row}"}]
    doc.events["onActivate"] = [{"op": "focus", "control": "join_newlist"}]

    sizes = Sizes(None)
    tl = doc.timelines.items

    # Source + quick actions row
    top_chips = [
        touch_chip(doc, f"join_{ident}", key, {"action": verb}, theme=theme,
                   active=_s("join.lan") if lan else _not(_s("join.lan")))
        for ident, key, verb, lan in TAG_KEYS
    ]
    top_chips += [
        touch_chip(doc, "join_refresh", "#str_200028", {"action": "joinRefresh"}, theme=theme),
        touch_chip(doc, "join_newlist", "#str_200029", {"action": "joinNewList"}, theme=theme),
        touch_chip(doc, "join_ip", "#str_200025", {"event": "joinIpOpen"}, theme=theme),
        touch_chip(doc, "join_find", "#str_200182", {"event": "findOpen"}, theme=theme),
    ]
    top_bar = group("join-top-bar", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-bottom": length(6),
    }, top_chips)

    # Filter card: Mod stepper, Game Type stepper, Filter tags, Sort chips
    mod_step = _stepper_row(doc, "join_mod", "#str_223005", _s("join.mod"), MOD_SPIN[0][1], MOD_SPIN[1][1], theme=theme)
    gt_expr = _sel({"op": ">", "args": [_s("join.gameType"), 0]}, _s("join.gameTypeName"), FILTER_ALL_TYPES)
    gt_step = _stepper_row(doc, "join_gt", "#str_200039", gt_expr, GAMETYPE_SPIN[0], GAMETYPE_SPIN[1], theme=theme,
                           initial_value=FILTER_ALL_TYPES)
    f_chips = [
        touch_chip(doc, f"join_filter_{ident}", key, {"action": verb}, theme=theme, active=_s(st))
        for ident, key, verb, st in FILTER_TAGS
    ]
    search_chip = touch_chip(doc, "join_search", PLACEHOLDER, {"action": "joinSearchClear"}, theme=theme,
                             active=_ne(_s("join.search"), ""))
    search_chip["properties"]["display"] = keyword("none")
    doc.bind("join_search.display", "join_search", "display", _sel(_ne(_s("join.search"), ""), "flex", "none"))
    doc.bind("join_search-label.text", "join_search-label", "text", _s("join.search"))
    f_chips.append(search_chip)
    f_bar = group("join-filters", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-bottom": length(4),
    }, f_chips)
    sort_chips = [
        touch_chip(doc, f"heading-{col}", key, {"action": verb}, theme=theme, active=_eq(_s("join.sort"), s_id))
        for col, s_id, key, verb in (
            ("name", 1, "#str_200036", "joinSortName"), ("ping", 0, "#str_200037", "joinSortPing"),
            ("players", 2, "#str_200038", "joinSortPlayers"), ("type", 3, "#str_200039", "joinSortGameType"),
            ("map", 4, "#str_200040", "joinSortMap"),
        )
    ]
    sort_chips.append(touch_chip(doc, "join_clearsort", "#str_200951", {"action": "joinClearSort"}, theme=theme))
    sort_bar = group("join-sorts", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "width": length(100, "%"),
    }, sort_chips)
    controls_card = touch_card("join-controls", theme, [mod_step, gt_step, f_bar, sort_bar], pad_x=12, pad_y=10, margin_bottom=8)

    # Scan progress & status strip
    p_fill = group("join-load-fill", {
        "position": keyword("relative"), "display": keyword("none"), "height": length(5), "width": length(0, "%"),
        "background-color": colour(rgb(b.PROGRESS, 0.85)),
    })
    doc.bind("join-load-fill.width", "join-load-fill", "width", {"op": "*", "args": [{"op": "clamp", "args": [_s("join.progress"), 0, 1]}, 100]})
    doc.bind("join-load-fill.display", "join-load-fill", "display", _sel({"op": ">", "args": [_s("join.progress"), 0]}, "block", "none"))
    p_track = group("join-load-track", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"), "height": length(5),
        "background-color": colour([1, 1, 1, 0.14]), "margin-bottom": length(4),
    }, [p_fill])
    status_line = _bound_label(doc, "join-status", "join.status", size=13, line=17, tint=list(theme.text_dim), margin_bottom=2)
    notice_line = _bound_label(doc, "join-load-notice", "join.notice", size=13, line=17, tint=rgb(VALUE), margin_bottom=6)

    # Empty state
    empty_shown = _and(_eq(_s("join.count"), 0), _not(_s("join.scanning")))
    filtered = {"op": ">", "args": [_s("join.listed"), 0]}
    e_head = label("join-empty-heading", "#str_231537", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font(theme.face), "font-size": length(17), "line-height": length(22),
        "color": colour(list(theme.text)), "margin-bottom": length(4),
    })
    doc.bind("join-empty-heading.text", "join-empty-heading", "text", _sel(filtered, "#str_231538", "#str_231537"))
    e_body = label("join-empty", "#str_231133", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font("lowpixel"), "font-size": length(14), "line-height": length(19),
        "color": colour(list(theme.text_dim)), "white-space": keyword("normal"), "margin-bottom": length(10),
    })
    doc.bind("join-empty.text", "join-empty", "text", _sel(filtered, "#str_231134", "#str_231133"))
    e_clr = button(sizes, tl, "join_emptyclear", "#str_231422", {"action": "joinClearFilters"}, theme=theme, primary=True, margin_bottom=0)
    e_new = button(sizes, tl, "join_emptynew", "#str_200029", {"action": "joinNewList"}, theme=theme, primary=True, margin_bottom=0)
    doc.bind("join_emptyclear.display", "join_emptyclear", "display", _sel(filtered, "block", "none"))
    doc.bind("join_emptynew.display", "join_emptynew", "display", _sel(filtered, "none", "block"))
    empty_card = touch_card("join-empty-card", theme, [e_head, e_body, e_clr, e_new], display="none")
    doc.bind("join-empty-card.display", "join-empty-card", "display", _sel(empty_shown, "block", "none"))

    # Server rows
    newer = button(sizes, tl, "servers-newer", "#str_231131", {"action": "serversNewer"}, theme=theme, font_size=14, pad_y=12)
    newer["properties"]["display"] = keyword("none")
    doc.bind("servers-newer.display", "servers-newer", "display", _sel({"op": ">", "args": [_s("join.first"), 0]}, "block", "none"))
    rows = []
    lit_cols = [rgb(c, 0.92) for c in QUALITY_COLORS]
    for index in range(JOIN_ROWS):
        ident, key = f"server-{index}", f"join.row{index}"
        for col in ("fav", "lock", "ded", "rep"):
            doc.state[f"{key}.{col}"] = {"type": "boolean", "initial": False}
        for col in ("name", "ping", "players", "type", "map", "shot"):
            doc.state[f"{key}.{col}"] = {"type": "string", "initial": ""}
        doc.state[f"{key}.quality"] = {"type": "number", "initial": 0}
        chosen = {"op": "+", "args": [_s("join.first"), index]}
        ev = f"serverRow{index}"
        doc.events[ev] = [
            {"op": "if", "condition": _eq(_s("join.selected"), chosen),
             "then": [{"op": "focus", "control": "join_server"}],
             "else": [{"op": "setState", "values": {"join.pick": index}}, {"op": "action", "action": "joinPick"}]}
        ]
        icons = []
        for kind in ("fav", "lock", "ded", "rep"):
            ic = symbol(f"{ident}-{kind}", kind)
            ic["properties"].update({"position": keyword("relative"), "margin-right": length(4), "flex-shrink": number(0)})
            doc.bind(f"{ident}-{kind}.display", f"{ident}-{kind}", "display", _sel(_s(f"{key}.{kind}"), "block", "none"))
            icons.append(ic)
        sname = _bound_label(doc, f"{ident}-name", f"{key}.name", size=15, line=20, tint=list(theme.text), nowrap=True, margin_bottom=0)
        sname["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0), "margin-right": length(6)})
        # 4 quality bars + ping
        q = _s(f"{key}.quality")
        bars = []
        for bar in range(1, 5):
            bh = 4 + (bar - 1) * 3
            bn = group(f"{ident}-bar-{bar}", {
                "position": keyword("relative"), "display": keyword("block"),
                "width": length(3), "height": length(bh), "margin-right": length(2),
                "background-color": colour(BAR_UNLIT),
            })
            doc.bind(f"{ident}-bar-{bar}.background-color", f"{ident}-bar-{bar}", "background-color", [
                _sel({"op": ">=", "args": [q, bar]},
                     _sel({"op": ">=", "args": [q, 3]}, lit_cols[2][c],
                          _sel(_eq(q, 2), lit_cols[1][c], lit_cols[0][c])), BAR_UNLIT[c])
                for c in range(4)
            ])
            bars.append(bn)
        q_box = group(f"{ident}-q", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                     "align-items": keyword("flex-end"), "margin-right": length(4), "flex-shrink": number(0)}, bars)
        sping = _bound_label(doc, f"{ident}-ping", f"{key}.ping", size=13, line=18, tint=rgb(VALUE), nowrap=True, margin_bottom=0, align="right")
        sping["properties"].update({"width": keyword("auto"), "flex-shrink": number(0)})
        line1 = group(f"{ident}-l1", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                      "align-items": keyword("center"), "width": length(100, "%"), "margin-bottom": length(4),
                                      "pointer-events": keyword("none")}, [*icons, sname, q_box, sping])
        stype = _bound_label(doc, f"{ident}-type", f"{key}.type", size=12, line=16, tint=list(theme.text_dim), nowrap=True, margin_bottom=0)
        smap = _bound_label(doc, f"{ident}-map", f"{key}.map", size=12, line=16, tint=list(theme.text_dim), nowrap=True, margin_bottom=0)
        splay = _bound_label(doc, f"{ident}-players", f"{key}.players", size=12, line=16, tint=list(theme.text), nowrap=True, margin_bottom=0, align="right")
        stype["properties"].update({"width": keyword("auto"), "flex-shrink": number(1), "margin-right": length(8)})
        smap["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0), "margin-right": length(8)})
        splay["properties"].update({"width": keyword("auto"), "flex-shrink": number(0)})
        line2 = group(f"{ident}-l2", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                      "align-items": keyword("center"), "width": length(100, "%"), "pointer-events": keyword("none")},
                      [stype, smap, splay])
        card = touch_list_card(doc, ident, PLACEHOLDER, {"event": ev}, [line1, line2], theme=theme,
                               selected=_eq(_s("join.selected"), chosen), min_h=62)
        doc.bind(f"{ident}.display", ident, "display", _sel({"op": "<", "args": [chosen, _s("join.count")]}, "block", "none"))
        rows.append(card)

    older = button(sizes, tl, "servers-older", "#str_231132", {"action": "serversOlder"}, theme=theme, font_size=14, pad_y=12)
    older["properties"]["display"] = keyword("none")
    doc.bind("servers-older.display", "servers-older", "display",
             _sel({"op": "<", "args": [{"op": "+", "args": [_s("join.first"), JOIN_ROWS]}, _s("join.count")]}, "block", "none"))

    # Sticky selected-server footer
    sel_ok = {"op": ">=", "args": [_s("join.selected"), 0]}
    join_btn = button(sizes, tl, "join_server", "#str_200031", {"action": "joinServer"}, theme=theme, primary=True,
                      font_size=12, line_height=16, pad_y=12, margin_bottom=0, marker=False)
    spec_btn = button(sizes, tl, "join_spectate", SPECTATE_KEY, {"action": "joinSpectate"}, theme=theme,
                      font_size=12, line_height=16, pad_y=12, margin_bottom=0, marker=False)
    fav_btn = button(sizes, tl, "join_favorite", FAVORITE_KEYS[0], {"action": "joinFavorite"}, theme=theme,
                     font_size=12, line_height=16, pad_y=12, margin_bottom=0, marker=False)
    doc.bind("join_favorite-label.text", "join_favorite-label", "text", _sel(_s("join.favorite"), FAVORITE_KEYS[1], FAVORITE_KEYS[0]))
    for b_node in (join_btn, spec_btn, fav_btn):
        b_node["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(100), "margin-right": length(6)})
        lbl = next(c for c in b_node["children"] if c["id"].endswith("-label"))
        lbl["properties"].update({"padding-left": length(8), "padding-right": length(8), "text-align": keyword("center")})
        doc.bind(f"{b_node['id']}.enabled", b_node["id"], "enabled", sel_ok)
    fav_btn["properties"]["margin-right"] = length(0)
    f_rule = vector("join-footer-rule", {**absolute(left=0, top=0, right=0, height=1.5)}, [
        path("r", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.75)), 1.5))])
    footer = group("join-footer", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "row-gap": length(6), "width": length(100, "%"), "box-sizing": keyword("border-box"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP),
        "padding-top": length(8), "padding-bottom": length(8), "flex-shrink": number(0),
        "background-color": colour(list(theme.header_bg)),
    }, [f_rule, join_btn, spec_btn, fav_btn])

    # Touch Join IP & Find Player dialogs
    with touch_geometry():
        doc.events["joinAddressEntered"] = [{"op": "action", "action": "joinConnect"}]
        ip_field = text_row(doc, "join-address", "#str_200025", ROW_W_DP - 16, 20, "join.address",
                            "joinAddressEntered", ADDRESS_BYTES, ROW_H_DP, caption=False)
        ip_field["properties"].update({"width": length(100, "%"), "margin-bottom": length(8)})
        ip_err = _bound_label(doc, "join-address-error", "join.addressError", size=13, line=18, tint=rgb(ERROR), margin_bottom=6)
        ip_err["properties"]["display"] = keyword("none")
        doc.bind("join-address-error.display", "join-address-error", "display", _sel(_ne(_s("join.addressError"), ""), "block", "none"))
        your_ip = _kv_row(doc, "join-yourip", "#str_200180", "join.clientip", theme, val_color=rgb(VALUE))
        your_ip["properties"]["margin-bottom"] = length(12)
        doc.events["joinIpConnect"] = [{"op": "if", "condition": _ne(_s("join.address"), ""), "then": [{"op": "action", "action": "joinConnect"}]}]
        doc.events["joinIpOpen"] = [{"op": "setState", "values": {"join.addressError": ""}}, {"op": "call", "event": "joinIpModalShow"}]
        ip_modal = touch_modal(doc, "joinIpModal", "#str_200025", extra_contents=[ip_field, ip_err, your_ip],
                               yes_key="#str_200171", yes_event="joinIpConnect", no_key="#str_200168",
                               initial="join-address", theme=theme)
        doc.bind("joinIpModal_yes.enabled", "joinIpModal_yes", "enabled", _ne(_s("join.address"), ""))

        search_steps = [{"op": "action", "action": "joinSearch"}, {"op": "call", "event": "findModalHide"}]
        doc.events["joinFindEntered"] = search_steps
        doc.events["findSearch"] = search_steps
        doc.events["findOpen"] = [{"op": "call", "event": "findModalShow"}]
        find_field = text_row(doc, "join-find", "#str_200254", ROW_W_DP - 16, 20, "join.find",
                              "joinFindEntered", FIND_BYTES, ROW_H_DP, allow_empty=True, caption=False)
        find_field["properties"].update({"width": length(100, "%"), "margin-bottom": length(12)})
        find_modal = touch_modal(doc, "findModal", "#str_200182", extra_contents=[find_field],
                                 yes_key="#str_200257", yes_event="findSearch", no_key="#str_200168",
                                 initial="join-find", theme=theme)

    header = touch_header(doc, "join_back", "#str_200187", back_event="onBack", theme=theme)
    return _page_shell(doc, "join", theme, header, [top_bar, controls_card, p_track, status_line, notice_line, empty_card, newer, *rows, older],
                       footer=[footer], overlays=[ip_modal, find_modal])


# ---------------------------------------------------------------- 9. Credits

def touch_credits() -> dict:
    """Dedicated touch Credits screen: crisp 60 physical-dp touch header with Back
    button over the full stock animated credits timeline, cleanly readable on phones."""
    from retained_credits import credits_document
    from retained_touch import declare_sources
    base = credits_document()
    declare_sources(base)
    # Replace the tiny desktop title/prompt-bar chrome with a touch-friendly
    # header bar scaled to physical dp over the preserved 720 dp animated stage.
    theme = MARINE_THEME
    sizes = Sizes(base.setdefault("bindings", []))
    tl = base.setdefault("timelines", [])
    back = button(sizes, tl, "credits_back_touch", "#str_230045", {"action": "back"},
                  width="auto", theme=theme, chevron="left", font_size=14, line_height=20, pad_y=12, nowrap=True, margin_bottom=0)
    sizes.set(back, {"margin-right": 10, "min-width": 96})
    mark = _marker_node(sizes, "credits-mark", theme, rgb(theme.marker), left=0, top=0, size=7, opacity=0.85)
    mark["properties"].update({"position": keyword("relative"), "left": length(0), "top": length(0)})
    sizes.set(mark, {"margin-right": 8})
    title = label("credits-touch-title", "#str_200012", {
        "position": keyword("relative"), "display": keyword("block"), "flex-grow": number(1), "min-width": length(0),
        "font-family": font(theme.face), "color": colour(list(theme.text)),
        "white-space": keyword("nowrap"), "overflow": keyword("hidden"),
    })
    sizes.set(title, {"font-size": 18, "line-height": 26})
    rule = vector("credits-hrule", {**absolute(left=0, bottom=0, right=0, height=1.5), "pointer-events": keyword("none")}, [
        path("r", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.75)), 1.5))])
    header = sizes.set(group("touch-header", {
        **absolute(left=0, top=0, right=0),
        "display": keyword("flex"), "flex-direction": keyword("row"), "align-items": keyword("center"),
        "box-sizing": keyword("border-box"), "background-color": colour(list(theme.header_bg)),
    }, [rule, back, mark, title]), {"min-height": HEADER_DP, "padding-left": 8, "padding-right": 12, "padding-top": 4, "padding-bottom": 4})
    # Hide the desktop prompt chrome in this touch variant document.
    for node in b.walk_nodes(base["root"]):
        if node.get("id") == "credits-chrome":
            node["properties"]["display"] = keyword("none")
    base["root"]["children"].append(header)
    base["events"]["onActivate"].append({"op": "focus", "control": "credits_back_touch"})
    return base


# --------------------------------------------------- 10. Touch On-Screen Keyboard

def touch_keyboard() -> dict:
    """Dedicated 1:1 physical-dp On-Screen Keyboard (guis/menu/touch/keyboard.rui).
    Preserves the exact 'osk-panel' node ID (checked by UI_RetainedPointerOver in
    Session_menu.cpp), every osk.* state and verb, and docks cleanly across 100%
    of narrow 360 dp portrait phones (up to 680 dp on tablets) with 46 dp tall
    chamfered Quake 4 keys."""
    from retained_keyboard import (
        COLUMNS, COMPLETE, CONSOLE_KEYS, DELETE, DONE, FIRST_FOCUS, FUNCTIONS,
        KEYS, ROWS, SHIFT, SPACE,
    )
    theme = MARINE_THEME
    doc = Document("openq4.keyboard")
    doc.state.update({
        "osk.pick": {"type": "number", "initial": -1},
        "osk.shift": {"type": "boolean", "initial": False},
        "osk.top": {"type": "boolean", "initial": False},
        "osk.layerName": {"type": "string", "initial": ""},
        "osk.console": {"type": "boolean", "initial": False},
    })
    console = _s("osk.console")
    doc.session("oskKey", "oskKey")
    doc.session("oskCancel", "oskCancel")
    doc.events["onBack"] = [{"op": "action", "action": "oskCancel"}]
    doc.events["onActivate"] = [{"op": "focus", "control": f"osk-key-{FIRST_FOCUS}"}]

    KEY_H = 46.0

    def osk_key(ident: str, label_node: dict, control: dict, *, grow: float = 1.0,
                extra: list = (), selected=None, primary: bool = False) -> dict:
        cut = 6.0
        shape = [(0, 0), ({"fraction": 1}, 0), ({"fraction": 1}, {"fraction": 1}),
                 (cut, {"fraction": 1}), (0, {"fraction": 1, "dp": -cut})]
        rail = [(0.75, 0), (0.75, {"fraction": 1, "dp": -cut}), (cut, {"fraction": 1, "dp": -0.75}),
                ({"fraction": 1}, {"fraction": 1, "dp": -0.75})]
        plate = vector(f"{ident}-bg", {**FULL, "pointer-events": keyword("none")}, [
            path("f", shape, fill=solid([0.06, 0.075, 0.045, 0.96] if primary else [0.035, 0.045, 0.028, 0.94])),
            path("r", rail, closed=False, stroke=stroke(solid(rgb(ORANGE if primary else theme.rail_bright, 0.85 if primary else 0.55)), 1.2)),
        ])
        hot = vector(f"{ident}-hot", {**FULL, "opacity": number(0), "pointer-events": keyword("none")}, [
            path("h", shape, fill=solid(rgb(ORANGE, 0.35)))])
        parts = [plate, hot]
        if selected is not None:
            sel = vector(f"{ident}-sel", {**FULL, "display": keyword("none"), "pointer-events": keyword("none")}, [
                path("s", shape, fill=solid(rgb(ORANGE, 0.28)), stroke=stroke(solid(rgb(ORANGE)), 1.5))])
            doc.bind(f"{ident}-sel.display", f"{ident}-sel", "display", _sel(selected, "block", "none"))
            parts.append(sel)
        parts.extend([label_node, *extra])
        ids = doc.states(ident, {
            "default": [(f"{ident}-hot", "opacity", number(0))],
            "hover": [(f"{ident}-hot", "opacity", number(0.65))],
            "focus": [(f"{ident}-hot", "opacity", number(1))],
            "pressed": [(f"{ident}-hot", "opacity", number(1))],
            "disabled": [(f"{ident}-hot", "opacity", number(0))],
        })
        return group(ident, {
            "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
            "align-items": keyword("center"), "justify-content": keyword("center"),
            "flex-grow": number(grow), "flex-shrink": number(1), "width": length(0), "min-width": length(0),
            "height": length(KEY_H), "margin-left": length(1.5), "margin-right": length(1.5),
            "overflow": keyword("hidden"),
        }, parts, control={"role": "button", **control, "states": ids})

    def key_text(ident: str, key: str, size: float = 18.0) -> dict:
        return label(f"{ident}-label", key, {
            "position": keyword("relative"), "display": keyword("block"),
            "font-family": font("lowpixel"), "font-size": length(size), "line-height": length(KEY_H),
            "color": colour([1, 1, 1, 0.94]), "text-align": keyword("center"),
            "white-space": keyword("pre"), "overflow": keyword("hidden"), "pointer-events": keyword("none"),
        })

    # 4 rows x 11 character keys
    grid_rows = []
    for r in range(ROWS):
        row_keys = []
        for c in range(COLUMNS):
            idx = r * COLUMNS + c
            ident, state = f"osk-key-{idx}", f"osk.key{idx}"
            doc.state[state] = {"type": "string", "initial": ""}
            doc.events[f"oskKey{idx}"] = [{"op": "setState", "values": {"osk.pick": idx}}, {"op": "action", "action": "oskKey"}]
            lbl = key_text(ident, PLACEHOLDER, 18.0)
            doc.bind(f"{ident}-label.text", f"{ident}-label", "text", _s(state))
            row_keys.append(osk_key(ident, lbl, {"label": SPACE, "event": f"oskKey{idx}"}))
        grid_rows.append(group(f"osk-row-{r}", {
            "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
            "width": length(100, "%"), "margin-bottom": length(4),
        }, row_keys))

    # Function row (proportional flex-grow weights so all 7 buttons fit 360 dp cleanly)
    fn_weights = {"shift": 1.35, "layer": 1.15, "space": 2.2, "left": 0.85, "right": 0.85, "delete": 1.45, "done": 1.45}
    fn_nodes = []
    for name, verb, _width, key, _glyph, shortcut in FUNCTIONS:
        ident = f"osk-{name}"
        doc.session(verb, verb)
        doc.events[f"{verb}Pressed"] = [{"op": "action", "action": verb}]
        doc.events[shortcut] = [{"op": "action", "action": verb}]
        extra = []
        if name in ("left", "right"):
            pts = [(11, 4), (4, 10), (11, 16)] if name == "left" else [(4, 4), (11, 10), (4, 16)]
            lbl = vector(f"{ident}-arrow", {"position": keyword("relative"), "display": keyword("block"),
                                            "width": length(15), "height": length(20), "pointer-events": keyword("none")}, [
                path("c", pts, closed=False, stroke=stroke(solid([1, 1, 1, 0.92]), 2.0))])
        elif key is None:
            lbl = key_text(ident, PLACEHOLDER, 13.0)
            doc.bind(f"{ident}-label.text", f"{ident}-label", "text", _s("osk.layerName"))
        else:
            lbl = key_text(ident, key, 12.0)
            if name == "done":
                ent = vector(f"{ident}-enter", {"position": keyword("relative"), "display": keyword("none"),
                                                "width": length(22), "height": length(16), "pointer-events": keyword("none")}, [
                    path("s", [(19, 2), (19, 11), (3, 11)], closed=False, stroke=stroke(solid([1, 1, 1, 0.94]), 2.0)),
                    path("h", [(8, 6), (3, 11), (8, 15)], closed=False, stroke=stroke(solid([1, 1, 1, 0.94]), 2.0))])
                doc.bind(f"{ident}-label.display", f"{ident}-label", "display", _sel(console, "none", "block"))
                doc.bind(f"{ident}-enter.display", f"{ident}-enter", "display", _sel(console, "block", "none"))
                extra.append(ent)
        fn_nodes.append(osk_key(ident, lbl, {"label": key or SPACE, "event": f"{verb}Pressed"},
                                grow=fn_weights[name], extra=extra,
                                selected=_s("osk.shift") if name == "shift" else None,
                                primary=(name == "done")))
    fn_row = group("osk-fn-row", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "width": length(100, "%"),
    }, fn_nodes)

    # Console row (shown only when osk.console is true)
    con_nodes = []
    for name, verb, _width, key, _glyph, shortcut, arrow_shape in CONSOLE_KEYS:
        ident = f"osk-{name}"
        doc.session(verb, verb)
        doc.events[f"{verb}Pressed"] = [{"op": "action", "action": verb}]
        if shortcut:
            doc.events[shortcut] = [{"op": "if", "condition": console, "then": [{"op": "action", "action": verb}]}]
        if arrow_shape is not None:
            down, count = arrow_shape
            paths = []
            for k in range(count):
                y = 6 + k * 6
                pts = [(2, y - 2), (8, y + 3), (14, y - 2)] if down else [(2, y + 3), (8, y - 2), (14, y + 3)]
                paths.append(path(f"c{k}", pts, closed=False, stroke=stroke(solid([1, 1, 1, 0.9]), 2.0)))
            lbl = vector(f"{ident}-arrow", {"position": keyword("relative"), "display": keyword("block"),
                                            "width": length(16), "height": length(18), "pointer-events": keyword("none")}, paths)
        else:
            lbl = key_text(ident, key, 12.0)
        con_nodes.append(osk_key(ident, lbl, {"label": key or SPACE, "event": f"{verb}Pressed"},
                                 grow=2.0 if name == "complete" else 1.0))
    con_row = group("osk-console-row", {
        "position": keyword("relative"), "display": keyword("none"), "flex-direction": keyword("row"),
        "width": length(100, "%"), "margin-top": length(4),
    }, con_nodes)
    doc.bind("osk-console-row.display", "osk-console-row", "display", _sel(console, "flex", "none"))

    # CRITICAL: keep exact node ID 'osk-panel' for UI_RetainedPointerOver!
    frame = touch_card_frame("osk-backing", theme, Sizes(None))
    panel = group("osk-panel", {
        "position": keyword("relative"), "display": keyword("block"),
        "width": length(680), "max-width": length(100, "%"),
        "margin-left": keyword("auto"), "margin-right": keyword("auto"),
        "box-sizing": keyword("border-box"),
        "padding-left": length(6), "padding-right": length(6),
        "padding-top": length(8), "padding-bottom": length(8),
    }, [frame, *grid_rows, fn_row, con_row])
    dock = group("osk-dock", {
        **FULL, "display": keyword("flex"), "flex-direction": keyword("column"),
        "justify-content": keyword("flex-end"), "box-sizing": keyword("border-box"),
        "padding-left": length(4), "padding-right": length(4),
        "padding-top": length(8), "padding-bottom": length(8),
        "pointer-events": keyword("none"),
    }, [panel])
    # Re-enable pointer events on the panel itself so taps outside pass through.
    panel["properties"]["pointer-events"] = keyword("auto")
    doc.bind("osk-dock.justify-content", "osk-dock", "justify-content", _sel(_s("osk.top"), "flex-start", "flex-end"))
    return _finish(doc, group("screen", {
        **FULL, "font-family": font("lowpixel"), "font-size": length(16), "color": colour([1, 1, 1, 0.92]),
    }, [dock]))
