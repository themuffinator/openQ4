"""Dedicated no-canvas touch screens for multiplayer hosting and in-match UI:
Create Server, Welcome, Escape (Team/Players/Vote/Match/Settings/Voice/Server/
Admin), Buy Menu and Match Summary (docs/dev/ui/interface-variants.md; roadmap
AND-04.3 and AND-04.4).

Every document drops the 720 dp desktop canvas so 1 dp equals 1 physical dp,
using 44-58 dp touch controls, 46 dp choice popups, single-column 360 dp phone
fit with 2-up landscape/tablet flow, and authentic Quake 4 military-instrument
styling."""
from __future__ import annotations

import build_retained_screens as b
import hud_svg
from build_retained_screens import (
    EASE_OUT, FULL, OLIVE, ORANGE, VALUE, Document, absolute, colour, font,
    group, keyword, label, length, linear, number, path, picture, rgb, solid,
    stroke, track, transform, typeface, vector,
)
from retained_touch import (
    COLUMN_DP, FOOTER_PAD_DP, HEADER_DP, MARGIN_DP, MARINE_THEME, ROW_H_DP,
    ROW_W_DP, Sizes, TouchTheme, _centre_sliders, _marker_node, button, heading,
    touch_backdrop, touch_card_frame, touch_geometry, touch_header,
    touch_subpage,
)
from retained_touch_screens import (
    DONE, ERROR, PLACEHOLDER, _and, _bound_label, _eq, _finish, _kv_row, _ne,
    _not, _or, _page_shell, _s, _sel, touch_card, touch_chip, touch_list_card,
    touch_modal,
)


# ------------------------------------------------------- shared MP touch parts

def _touch_ban_modal(doc: Document, prefix: str = "create", pick_key: str | None = None,
                     pick_verb: str = "createBanPick", remove_verb: str = "createBanRemove",
                     details: bool = False) -> dict:
    """Touch-native PLAYER BAN LIST modal (Create Server & Escape Admin)."""
    from retained_create_server import BAN_ROWS
    theme = MARINE_THEME
    pick_key = pick_key or f"{prefix}.ban_pick"
    doc.state.update({
        f"{prefix}.ban_count": {"type": "number", "initial": 0},
        f"{prefix}.ban_selected": {"type": "number", "initial": -1},
        pick_key: {"type": "number", "initial": -1},
    })
    doc.session(pick_verb, pick_verb)
    doc.session(remove_verb, remove_verb)

    empty = label("ban-empty", "#str_231130", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font("lowpixel"), "font-size": length(14), "line-height": length(20),
        "color": colour(list(theme.text_dim)), "margin-bottom": length(10),
    })
    doc.bind("ban-empty.display", "ban-empty", "display", _sel(_eq(_s(f"{prefix}.ban_count"), 0), "block", "none"))

    rows = []
    for idx in range(BAN_ROWS):
        ident, key = f"ban-row-{idx}", f"{prefix}.ban{idx}"
        doc.state[f"{key}.name"] = {"type": "string", "initial": ""}
        doc.state[f"{key}.guid"] = {"type": "string", "initial": ""}
        parts = [
            _bound_label(doc, f"{ident}-name", f"{key}.name", size=14, line=18, tint=list(theme.text), nowrap=True, margin_bottom=2),
            _bound_label(doc, f"{ident}-guid", f"{key}.guid", size=12, line=16, tint=list(theme.text_dim), nowrap=True, margin_bottom=0),
        ]
        if details:
            doc.state[f"{key}.detail"] = {"type": "string", "initial": ""}
            parts.append(_bound_label(doc, f"{ident}-detail", f"{key}.detail", size=12, line=16, tint=rgb(VALUE), nowrap=True, margin_bottom=0))
        ev = f"banRow{idx}"
        doc.events[ev] = [
            {"op": "if", "condition": _eq(_s(f"{prefix}.ban_selected"), idx),
             "then": [{"op": "focus", "control": "banModal_yes"}],
             "else": [{"op": "setState", "values": {pick_key: idx}}, {"op": "action", "action": pick_verb}]}
        ]
        card = touch_list_card(doc, ident, PLACEHOLDER, {"event": ev}, parts, theme=theme,
                               selected=_eq(_s(f"{prefix}.ban_selected"), idx), min_h=50, margin_bottom=6)
        doc.bind(f"{ident}.display", ident, "display", _sel({"op": "<", "args": [idx, _s(f"{prefix}.ban_count")]}, "block", "none"))
        rows.append(card)

    list_box = group("ban-list", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "max-height": length(240), "overflow": keyword("auto"), "margin-bottom": length(10),
    }, [empty, *rows])
    doc.events["banRemoveConfirmed"] = [
        {"op": "if", "condition": {"op": ">=", "args": [_s(f"{prefix}.ban_selected"), 0]},
         "then": [{"op": "action", "action": remove_verb}]}
    ]
    modal = touch_modal(doc, "banModal", "#str_200921", extra_contents=[list_box],
                        yes_key="#str_200922", yes_event="banRemoveConfirmed", no_key="#str_200923", theme=theme)
    doc.bind("banModal_yes.enabled", "banModal_yes", "enabled", {"op": ">=", "args": [_s(f"{prefix}.ban_selected"), 0]})
    return modal


def _touch_weapon_order_modal(doc: Document) -> dict:
    """Touch-native WEAPON ORDER modal for Escape Settings -> HUD."""
    from retained_mp_menus import value_row
    from retained_player_setup import (
        WEAPON_ORDER_HINT, WEAPON_ORDER_LABEL, WEAPON_ORDER_RESET,
        WEAPON_ORDER_ROWS, WEAPON_ORDER_TITLE, WEAPON_ORDER_USE,
    )
    theme = MARINE_THEME
    doc.state.update({
        "order.on": {"type": "boolean", "initial": False},
        "order.picked": {"type": "number", "initial": -1},
        "order.pick": {"type": "number", "initial": -1},
    })
    doc.session("weaponOrderPick", "weaponOrderPick")
    doc.session("weaponOrderReset", "weaponOrderReset")
    doc.actions["weaponOrderEnable"] = {"operation": "session.menuValue", "input": "boolean",
                                        "arguments": {"command": "weaponOrderEnable", "value": {"input": "value"}}}
    on = _s("order.on")
    with touch_geometry():
        sw = value_row(doc, "order-use", WEAPON_ORDER_USE, "toggle", ROW_W_DP - 16, 200.0,
                       value=on, action="weaponOrderEnable", row_h=ROW_H_DP)
        sw["properties"].update({"width": length(100, "%"), "margin-bottom": length(8)})
    hint = label("order-hint", WEAPON_ORDER_HINT, {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "font-family": font("lowpixel"), "font-size": length(13), "line-height": length(18),
        "color": colour(list(theme.text_dim)), "white-space": keyword("normal"), "margin-bottom": length(8),
    })
    rows = []
    for idx in range(WEAPON_ORDER_ROWS):
        ident = f"order-row-{idx}"
        doc.state[f"order.row{idx}"] = {"type": "string", "initial": ""}
        ev = f"orderRow{idx}"
        doc.events[ev] = [{"op": "setState", "values": {"order.pick": idx}}, {"op": "action", "action": "weaponOrderPick"}]
        rk = label(f"{ident}-rank", PLACEHOLDER, {
            "position": keyword("relative"), "display": keyword("block"), "width": length(26),
            "font-family": font("lowpixel"), "font-size": length(14), "line-height": length(20),
            "color": colour(rgb(VALUE)), "flex-shrink": number(0),
        })
        doc.bind(f"{ident}-rank.text", f"{ident}-rank", "text", {"op": "numberText", "args": [idx + 1], "decimals": 0})
        nm = _bound_label(doc, f"{ident}-name", f"order.row{idx}", size=14, line=20, tint=list(theme.text), nowrap=True, margin_bottom=0)
        nm["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0)})
        rf = group(f"{ident}-rf", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                   "align-items": keyword("center"), "width": length(100, "%"), "pointer-events": keyword("none")}, [rk, nm])
        card = touch_list_card(doc, ident, WEAPON_ORDER_LABEL, {"event": ev}, [rf], theme=theme,
                               selected=_eq(_s("order.picked"), idx), min_h=46, display="block", margin_bottom=5)
        doc.bind(f"{ident}.enabled", ident, "enabled", on)
        doc.bind(f"{ident}.opacity", ident, "opacity", _sel(on, 1, 0.38))
        rows.append(card)
    list_box = group("order-list", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "max-height": length(240), "overflow": keyword("auto"), "margin-bottom": length(10),
    }, rows)
    doc.events["weaponOrderResetPressed"] = [{"op": "action", "action": "weaponOrderReset"}]
    return touch_modal(doc, "weaponOrderModal", WEAPON_ORDER_TITLE, extra_contents=[sw, hint, list_box],
                       yes_key=WEAPON_ORDER_RESET, yes_event="weaponOrderResetPressed",
                       no_key="#str_200923", initial="order-use", theme=theme)


def _mp_overlay_motion(doc: Document, tabs: list, focus: list) -> None:
    """Shared open/release/unrelease/tab motion contract for Welcome, Escape,
    Buy and Summary touch overlays."""
    from retained_mp_menus import OPEN_MS, REDUCED_MS, RELEASE_MS, RISE_MS, SOFT_FOCUS_BLUR, SOFT_FOCUS_SATURATION
    blur, tint = length(SOFT_FOCUS_BLUR), number(SOFT_FOCUS_SATURATION)
    none_blur, none_tint = length(0), number(1)

    def opening(ident: str, ramp: float, fade: float, essential: bool | None = None) -> None:
        doc.timelines.add(ident, max(ramp, fade), essential=essential, tracks=[
            track("scene-softfocus", "backdrop-blur", [(0, none_blur), (1, none_blur), (ramp, blur)]),
            track("scene-softfocus", "backdrop-saturate", [(0, none_tint), (1, none_tint), (ramp, tint)]),
            track("scrim", "opacity", [(0, number(0)), (1, number(0)), (ramp, number(1))]),
            track("card", "opacity", [(0, number(0)), (1, number(0), EASE_OUT), (fade, number(1))]),
        ])

    opening("open", OPEN_MS, RISE_MS)
    opening("open-reduced", REDUCED_MS, REDUCED_MS, essential=True)
    doc.timelines.add("release", RELEASE_MS, [
        track("scene-softfocus", "backdrop-blur", [(0, blur), (RELEASE_MS, none_blur)]),
        track("scene-softfocus", "backdrop-saturate", [(0, tint), (RELEASE_MS, none_tint)]),
        track("scrim", "opacity", [(0, number(1)), (RELEASE_MS, number(0))]),
    ])
    doc.timelines.add("unrelease", OPEN_MS, [
        track("scene-softfocus", "backdrop-blur", [(0, none_blur), (1, none_blur), (OPEN_MS, blur)]),
        track("scene-softfocus", "backdrop-saturate", [(0, none_tint), (1, none_tint), (OPEN_MS, tint)]),
        track("scrim", "opacity", [(0, number(0)), (1, number(0)), (OPEN_MS, number(1))]),
        track("card", "opacity", [(0, number(1)), (OPEN_MS, number(1))]),
    ])

    stop_voice = []
    if any(ident == "voice" for ident, *_ in tabs):
        doc.actions["voiceTestStop"] = {"operation": "settings.player.set",
                                        "arguments": {"cvar": "s_voiceChatTest", "value": False}}
        stop_voice = [{"op": "if", "condition": _s("cvar.s_voiceChatTest"),
                       "then": [{"op": "action", "action": "voiceTestStop"}]}]

    count = len(tabs)
    for index, (ident, *_rest) in enumerate(tabs):
        doc.events[f"tab_{ident}"] = [
            {"op": "if", "condition": _ne(_s("card.tab"), index),
             "then": [*stop_voice, {"op": "setState", "values": {"card.leaving": -1, "card.tab": index}}, *focus[index]]}
        ]
    for name, step in (("onTabPrevious", -1), ("onTabNext", 1)):
        steps: list = []
        for index in reversed(range(count)):
            target = tabs[(index + step) % count][0]
            steps = [{"op": "if", "condition": _eq(_s("card.tab"), index),
                      "then": [{"op": "call", "event": f"tab_{target}"}], **({"else": steps} if steps else {})}]
        doc.events[name] = steps

    focus_cur: list = []
    for index in reversed(range(count)):
        focus_cur = [{"op": "if", "condition": _eq(_s("card.tab"), index),
                      "then": focus[index], **({"else": focus_cur} if focus_cur else {})}]
    doc.events["open"] = [
        *stop_voice,
        {"op": "setState", "values": {"card.released": False, "card.leaving": -1}},
        {"op": "if", "condition": _s("reduced_motion"),
         "then": [{"op": "playTimeline", "timeline": "open-reduced"}],
         "else": [{"op": "playTimeline", "timeline": "open"}]},
        *focus_cur,
    ]
    doc.events["release"] = [*stop_voice, {"op": "setState", "values": {"card.released": True}},
                             {"op": "playTimeline", "timeline": "release"}]
    doc.events["onActivate"] = [
        {"op": "if", "condition": _s("card.released"),
         "then": [{"op": "setState", "values": {"card.released": False}}, {"op": "playTimeline", "timeline": "unrelease"}]}
    ]
    doc.events["onBack"] = [{"op": "action", "action": "mpClose"}]


def _mp_action_card(doc: Document, ident: str, key: str, event: str, steps: list, *,
                    primary: bool = False, context_state: str | None = None) -> dict:
    """Touch action plate driven by mp.<key>.{shown,available,label,reason,detail}
    with padlock, inline detail/reason text and unavailable shake."""
    theme = MARINE_THEME
    for name, kind in (("shown", "boolean"), ("available", "boolean"), ("label", "string"), ("reason", "string"), ("detail", "string")):
        doc.state[f"{key}.{name}"] = {"type": kind, "initial": False if kind == "boolean" else ""}
    sizes = Sizes(None)
    tl = doc.timelines.items
    ctrl = {"event": event}
    if context_state:
        ctrl["context"] = _s(context_state)
    btn = button(sizes, tl, ident, PLACEHOLDER, ctrl, theme=theme, primary=primary, font_size=15, pad_y=12, margin_bottom=0)
    doc.bind(f"{ident}-label.text", f"{ident}-label", "text", _s(f"{key}.label"))
    doc.bind(f"{ident}.opacity", ident, "opacity", _sel(_s(f"{key}.available"), 1, 0.52))
    unavail = _not(_s(f"{key}.available"))
    reason = _bound_label(doc, f"{ident}-reason", f"{key}.reason", size=12, line=16, tint=rgb(ERROR), margin_bottom=0)
    detail = _bound_label(doc, f"{ident}-detail", f"{key}.detail", size=12, line=16, tint=list(theme.text_dim), margin_bottom=0)
    reason["properties"].update({"display": keyword("none"), "padding-left": length(14), "margin-top": length(2)})
    detail["properties"].update({"display": keyword("none"), "padding-left": length(14), "margin-top": length(2)})
    doc.bind(f"{ident}-reason.display", f"{ident}-reason", "display", _sel(_and(unavail, _ne(_s(f"{key}.reason"), "")), "block", "none"))
    doc.bind(f"{ident}-detail.display", f"{ident}-detail", "display", _sel(_and(_s(f"{key}.available"), _ne(_s(f"{key}.detail"), "")), "block", "none"))
    holder = group(f"{ident}-slot", {
        "position": keyword("relative"), "display": keyword("none"), "width": length(100, "%"),
        "margin-bottom": length(8), "transform": transform(), "flex-shrink": number(0),
    }, [btn, reason, detail])
    doc.bind(f"{ident}-slot.display", f"{ident}-slot", "display", _sel(_s(f"{key}.shown"), "block", "none"))
    shake = f"shake-{ident}"
    doc.timelines.add(shake, 260, [
        track(f"{ident}-slot", "transform", [(0, transform()), (50, transform(tx=-6)), (110, transform(tx=6)),
                                             (180, transform(tx=-3)), (260, transform())]),
    ])
    doc.events[event] = [{"op": "if", "condition": _s(f"{key}.available"), "then": steps,
                          "else": [{"op": "playTimeline", "timeline": shake}]}]
    return holder


def _touch_server_info(doc: Document) -> list:
    """Shared Server Info tab body for Welcome & Escape touch overlays."""
    from retained_mp_menus import ROTATION_SLOTS, RULES
    theme = MARINE_THEME
    doc.state.update({
        "mp.server.name": {"type": "string", "initial": ""},
        "mp.server.address": {"type": "string", "initial": ""},
        "mp.server.message": {"type": "string", "initial": ""},
        **{f"mp.rule{r}": {"type": "string", "initial": ""} for r in range(len(RULES))},
        **{f"mp.rotation{s}": {"type": "string", "initial": ""} for s in range(ROTATION_SLOTS)},
        "mp.rotation_count": {"type": "number", "initial": 0},
        "mp.rotation_current": {"type": "number", "initial": -1},
    })
    name = _bound_label(doc, "server-name", "mp.server.name", face="marine", size=18, line=24, tint=list(theme.text), margin_bottom=4)
    addr = _kv_row(doc, "server-addr", "#str_231030", "mp.server.address", theme, val_color=rgb(VALUE))
    msg = _bound_label(doc, "server-message", "mp.server.message", size=14, line=19, tint=rgb("#FFFF8D"), margin_bottom=4)
    msg["properties"]["white-space"] = keyword("pre-line")
    head_card = touch_card("server-head-card", theme, [name, addr, msg], margin_bottom=10)
    rule_rows = [_kv_row(doc, f"server-rule-{i}", key, f"mp.rule{i}", theme) for i, key in enumerate(RULES)]
    rules_card = touch_card("server-rules-card", theme, rule_rows, margin_bottom=10)

    rot_head = heading(Sizes(None), "server-rot-head", "#str_231029", theme=theme, size=14)
    rot_items = []
    for slot in range(ROTATION_SLOTS):
        lbl = _bound_label(doc, f"server-rotation-{slot}", f"mp.rotation{slot}", size=13, line=18,
                           tint=list(theme.text_dim), nowrap=True, margin_bottom=0)
        lbl["properties"].update({
            "display": keyword("none"), "width": keyword("auto"), "margin-right": length(10), "margin-bottom": length(4),
        })
        doc.bind(f"server-rotation-{slot}.display", f"server-rotation-{slot}", "display",
                 _sel({"op": "<", "args": [slot, _s("mp.rotation_count")]}, "block", "none"))
        hot = rgb(ORANGE)
        doc.bind(f"server-rotation-{slot}.color", f"server-rotation-{slot}", "color",
                 [_sel(_eq(_s("mp.rotation_current"), slot), hot[c], [1, 1, 1, 0.72][c]) for c in range(4)])
        rot_items.append(lbl)
    rot_flow = group("server-rot-flow", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "width": length(100, "%"),
    }, rot_items)
    rot_card = touch_card("server-rot-card", theme, [rot_head, rot_flow], display="none", margin_bottom=0)
    doc.bind("server-rot-card.display", "server-rot-card", "display", _sel({"op": ">", "args": [_s("mp.rotation_count"), 0]}, "block", "none"))
    return [head_card, rules_card, rot_card]


def _touch_rail_swatches(doc: Document, ident: str, state_key: str, set_state_key: str, verb: str) -> dict:
    """26 QL rainbow rail colour swatches for MP Welcome/Escape Settings."""
    from retained_mp_menus import RAIL_SWATCHES
    theme = MARINE_THEME
    doc.state.update({set_state_key: {"type": "number", "initial": -1}, state_key: {"type": "number", "initial": -1}})
    doc.session(verb, verb)
    nodes = []
    for idx, tint in enumerate(RAIL_SWATCHES):
        sid = f"{ident}-{idx}"
        selected = _eq(_s(state_key), idx)
        ring = group(f"{sid}-ring", {**absolute(left=1, top=1, width=32, height=32), "box-sizing": keyword("border-box"),
                                     "border-width": length(2), "border-color": colour(rgb(ORANGE)), "opacity": number(0),
                                     "pointer-events": keyword("none")})
        sel = group(f"{sid}-sel", {**absolute(left=1, top=1, width=32, height=32), "box-sizing": keyword("border-box"),
                                   "border-width": length(2), "border-color": colour([1, 1, 1, 0.95]),
                                   "display": keyword("none"), "pointer-events": keyword("none")})
        doc.bind(f"{sid}-sel.display", f"{sid}-sel", "display", _sel(selected, "block", "none"))
        chip = group(f"{sid}-chip", {**absolute(left=5, top=6, width=24, height=22), "background-color": colour([*tint, 1]),
                                     "pointer-events": keyword("none")})
        st = doc.states(sid, {s: [(f"{sid}-ring", "opacity", number(a))]
                              for s, a in (("default", 0), ("hover", 0.6), ("focus", 1), ("pressed", 1), ("disabled", 0))})
        ev = f"rail_{idx}"
        doc.events[ev] = [{"op": "setState", "values": {set_state_key: idx}}, {"op": "action", "action": verb}]
        nodes.append(group(sid, {"position": keyword("relative"), "display": keyword("block"),
                                 "width": length(34), "height": length(34), "margin-right": length(2), "margin-bottom": length(2),
                                 "flex-shrink": number(0)},
                           [ring, sel, chip], control={"role": "button", "label": "#str_200981", "event": ev, "states": st}))
    cap = label(f"{ident}-label", "#str_200981", {
        "position": keyword("relative"), "display": keyword("block"), "font-family": font("lowpixel"),
        "font-size": length(14), "line-height": length(18), "color": colour(list(theme.text)), "margin-bottom": length(6),
    })
    grid = group(f"{ident}-grid", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "justify-content": keyword("flex-start"), "width": length(100, "%"),
    }, nodes)
    card = touch_card(ident, theme, [cap, grid], pad_x=10, pad_y=8, margin_bottom=8)
    card["properties"].update({"width": length(ROW_W_DP), "max-width": length(100, "%")})
    return card


def _touch_player_roster(doc: Document, prefix: str, *, interactive: bool = False) -> tuple[list, list]:
    """Lean responsive touch player roster (Marine / Strogg / Spectators) for
    Welcome, Escape Players and Summary Statistics/Scoreboard."""
    from retained_mp_menus import BAND_TINTS, BOT_KEY, PLAYER_LISTS, PLAYER_ROWS, player_action
    theme = MARINE_THEME
    if interactive:
        doc.state.update({
            "card.client": {"type": "number", "initial": -1}, "mp.stat.client": {"type": "number", "initial": -1},
            "card.identity": {"type": "string", "initial": ""}, "mp.stat.identity": {"type": "string", "initial": ""},
        })
        player_action(doc, "mpSelectPlayer")

    nodes, focus_steps = [], []
    for kind, tints in PLAYER_LISTS:
        doc.state.update({
            f"mp.players.{kind}.shown": {"type": "boolean", "initial": False},
            f"mp.players.{kind}.title": {"type": "string", "initial": ""},
            f"mp.players.{kind}.color": {"type": "number", "initial": tints[0]},
            f"mp.players.{kind}.score": {"type": "string", "initial": ""},
            f"mp.players.{kind}.count": {"type": "number", "initial": 0},
        })
        band_id = f"{prefix}-{kind}-band"
        bg_c = []
        for ch in range(3):
            expr = rgb(BAND_TINTS[tints[-1]])[ch]
            for t in reversed(tints[:-1]):
                expr = _sel(_eq(_s(f"mp.players.{kind}.color"), t), rgb(BAND_TINTS[t])[ch], expr)
            bg_c.append(expr)
        b_title = _bound_label(doc, f"{band_id}-title", f"mp.players.{kind}.title", face="marine", size=14, line=24,
                               tint=[1, 1, 1, 0.96], nowrap=True, margin_bottom=0)
        b_score = _bound_label(doc, f"{band_id}-score", f"mp.players.{kind}.score", size=15, line=24,
                               tint=rgb(VALUE), nowrap=True, margin_bottom=0, align="right")
        b_title["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0)})
        b_score["properties"].update({"width": keyword("auto"), "flex-shrink": number(0), "margin-left": length(8)})
        band = group(band_id, {
            "position": keyword("relative"), "display": keyword("none"), "flex-direction": keyword("row"),
            "align-items": keyword("center"), "width": length(100, "%"), "height": length(28),
            "padding-left": length(10), "padding-right": length(10), "box-sizing": keyword("border-box"),
            "margin-top": length(6 if kind != "a" else 0), "margin-bottom": length(4),
            "background-color": colour(rgb(BAND_TINTS[tints[0]], 0.45)),
        }, [b_title, b_score])
        doc.bind(f"{band_id}.background-color", band_id, "background-color", [*bg_c, 0.45])
        listed = _s(f"mp.players.{kind}.shown") if kind != "s" else {"op": ">", "args": [_s("mp.players.s.count"), 0]}
        doc.bind(f"{band_id}.display", band_id, "display", _sel(listed, "flex", "none"))
        nodes.append(band)

        for row in range(PLAYER_ROWS):
            ident = f"{prefix}-{kind}-{row}"
            key = f"mp.players.{kind}{row}"
            doc.state.update({
                f"{key}.client": {"type": "number", "initial": -1}, f"{key}.identity": {"type": "string", "initial": ""},
                f"{key}.name": {"type": "string", "initial": ""}, f"{key}.score": {"type": "string", "initial": ""},
                f"{key}.ping": {"type": "string", "initial": ""}, f"{key}.friend": {"type": "boolean", "initial": False},
                f"{key}.muted": {"type": "boolean", "initial": False}, f"{key}.local": {"type": "boolean", "initial": False},
                f"{key}.bot": {"type": "boolean", "initial": False}, f"{key}.dead": {"type": "boolean", "initial": False},
                f"{key}.bars": {"type": "number", "initial": 0},
                **{f"{key}.bars_{ch}": {"type": "number", "initial": 1} for ch in "rgb"},
            })
            nm = _bound_label(doc, f"{ident}-name", f"{key}.name", size=14, line=20, tint=list(theme.text), nowrap=True, margin_bottom=0)
            nm["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0)})
            bot_b = label(f"{ident}-bot", BOT_KEY, {
                "position": keyword("relative"), "display": keyword("none"), "font-family": font("lowpixel"),
                "font-size": length(10), "line-height": length(14), "color": colour([0.06, 0.08, 0.04, 1]),
                "background-color": colour(rgb("#8B964B", 0.9)), "padding-left": length(5), "padding-right": length(5),
                "margin-left": length(6), "flex-shrink": number(0),
            })
            doc.bind(f"{ident}-bot.display", f"{ident}-bot", "display", _sel(_s(f"{key}.bot"), "block", "none"))
            sc = _bound_label(doc, f"{ident}-score", f"{key}.score", size=14, line=20, tint=rgb(VALUE), nowrap=True, margin_bottom=0, align="right")
            sc["properties"].update({"width": length(46), "flex-shrink": number(0), "margin-left": length(6)})
            pg = _bound_label(doc, f"{ident}-ping", f"{key}.ping", size=12, line=20, tint=list(theme.text_dim), nowrap=True, margin_bottom=0, align="right")
            pg["properties"].update({"width": length(40), "flex-shrink": number(0), "margin-left": length(6)})
            r_box = group(f"{ident}-row", {
                "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                "align-items": keyword("center"), "width": length(100, "%"), "opacity": number(1), "pointer-events": keyword("none"),
            }, [nm, bot_b, sc, pg])
            doc.bind(f"{ident}-row.opacity", f"{ident}-row", "opacity", _sel(_s(f"{key}.dead"), 0.5, 1))
            if interactive:
                ev = f"{prefix}_{kind}{row}"
                doc.events[ev] = [
                    {"op": "setState", "values": {"card.client": _s(f"{key}.client"), "card.identity": _s(f"{key}.identity")}},
                    {"op": "action", "action": "mpSelectPlayer"},
                ]
                sel_cond = _and({"op": ">=", "args": [_s(f"{key}.client"), 0]}, _eq(_s(f"{key}.client"), _s("mp.stat.client")))
                item = touch_list_card(doc, ident, PLACEHOLDER, {"event": ev, "context": _s(f"{key}.identity")}, [r_box],
                                       theme=theme, selected=sel_cond, min_h=44, margin_bottom=4)
            else:
                item = group(ident, {
                    "position": keyword("relative"), "display": keyword("none"), "width": length(100, "%"),
                    "min-height": length(34), "box-sizing": keyword("border-box"),
                    "padding-left": length(10), "padding-right": length(10),
                    "padding-top": length(6), "padding-bottom": length(6), "margin-bottom": length(3),
                    "background-color": colour([1, 1, 1, 0.08]),
                }, [r_box])
                doc.bind(f"{ident}.background-color", ident, "background-color",
                         [1, 1, 1, _sel(_s(f"{key}.local"), 0.24, 0.08)])
            doc.bind(f"{ident}.display", ident, "display", _sel({"op": "<", "args": [row, _s(f"mp.players.{kind}.count")]}, "block", "none"))
            nodes.append(item)
    if interactive:
        for kind, _ in reversed(PLAYER_LISTS):
            focus_steps.append({"op": "if", "condition": {"op": ">", "args": [_s(f"mp.players.{kind}.count"), 0]},
                                "then": [{"op": "focus", "control": f"{prefix}-{kind}-0"}]})
    return nodes, focus_steps


def _touch_player_stats_card(doc: Document, *, plates: bool = True, match_awards: bool = False) -> dict:
    """Responsive touch player stats card (K/D/S, weapon accuracy wrap grid,
    awards wrap grid, optional Mute/Friend plates or end-of-match awards)."""
    from retained_mp_menus import (
        ACCURACY_KEY, AWARDS, AWARDS_KEY, DEATHS_KEY, FLAG_AWARDS, KILLS_KEY,
        SCORE_KEY, WEAPONS, player_action,
    )
    theme = MARINE_THEME
    doc.state.update({
        "mp.stat.name": {"type": "string", "initial": ""}, "mp.stat.color": {"type": "number", "initial": 3},
        "mp.stat.kills": {"type": "string", "initial": ""}, "mp.stat.deaths": {"type": "string", "initial": ""},
        "mp.stat.score": {"type": "string", "initial": ""}, "mp.stat.flag_mode": {"type": "boolean", "initial": False},
        **{f"mp.stat.acc{w}": {"type": "string", "initial": ""} for w in range(len(WEAPONS))},
        **{f"mp.stat.award{a}": {"type": "string", "initial": ""} for a in range(len(AWARDS))},
    })
    st_name = _bound_label(doc, "stat-name", "mp.stat.name", face="marine", size=17, line=22, tint=list(theme.text), margin_bottom=8)
    kds = []
    for part, key in (("kills", KILLS_KEY), ("deaths", DEATHS_KEY), ("score", SCORE_KEY)):
        box = group(f"stat-{part}-box", {
            "position": keyword("relative"), "display": keyword("block"), "flex-grow": number(1), "margin-right": length(6),
        }, [
            label(f"stat-{part}-k", key, {"position": keyword("relative"), "display": keyword("block"),
                                          **typeface("lowpixel", 11, 14, list(theme.text_dim))}),
            _bound_label(doc, f"stat-{part}", f"mp.stat.{part}", size=19, line=24, tint=rgb(VALUE), margin_bottom=0),
        ])
        kds.append(box)
    kds_row = group("stat-kds", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                 "width": length(100, "%"), "margin-bottom": length(10)}, kds)

    acc_head = label("stat-acc-head", ACCURACY_KEY, {"position": keyword("relative"), "display": keyword("block"),
                                                     **typeface("lowpixel", 12, 16, list(theme.text_dim)), "margin-bottom": length(4)})
    acc_cells = []
    for idx, (_def, icon, tint) in enumerate(WEAPONS):
        quiet = _or(_eq(_s(f"mp.stat.acc{idx}"), "-"), _eq(_s(f"mp.stat.acc{idx}"), ""))
        ic = picture(f"stat-acc-{idx}-ic", f"gfx/guis/hud/icons/{icon}", {
            "position": keyword("relative"), "display": keyword("block"), "width": length(18), "height": length(18),
            "margin-right": length(4), "image-color": colour([*tint, 1]), "opacity": number(1), "flex-shrink": number(0),
        }, fit="contain")
        doc.bind(f"stat-acc-{idx}-ic.opacity", f"stat-acc-{idx}-ic", "opacity", _sel(quiet, 0.35, 1))
        val = _bound_label(doc, f"stat-acc-{idx}", f"mp.stat.acc{idx}", size=13, line=18, tint=list(theme.text), nowrap=True, margin_bottom=0)
        val["properties"]["width"] = length(36)
        acc_cells.append(group(f"stat-acc-{idx}-c", {
            "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
            "align-items": keyword("center"), "width": length(64), "margin-bottom": length(6), "margin-right": length(4),
        }, [ic, val]))
    acc_grid = group("stat-acc-grid", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                       "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-bottom": length(8)}, acc_cells)

    aw_head = label("stat-aw-head", AWARDS_KEY, {"position": keyword("relative"), "display": keyword("block"),
                                                 **typeface("lowpixel", 12, 16, list(theme.text_dim)), "margin-bottom": length(4)})
    aw_cells = []
    for idx, name in enumerate(AWARDS):
        earned = _and(_ne(_s(f"mp.stat.award{idx}"), "0"), _and(_ne(_s(f"mp.stat.award{idx}"), "-"), _ne(_s(f"mp.stat.award{idx}"), "")))
        ic = picture(f"stat-award-{idx}-ic", f"gfx/mp/awards/{name}", {
            "position": keyword("relative"), "display": keyword("block"), "width": length(20), "height": length(20),
            "margin-right": length(4), "opacity": number(1), "flex-shrink": number(0),
        }, fit="contain")
        doc.bind(f"stat-award-{idx}-ic.opacity", f"stat-award-{idx}-ic", "opacity", _sel(earned, 1, 0.35))
        val = _bound_label(doc, f"stat-award-{idx}", f"mp.stat.award{idx}", size=13, line=20, tint=rgb(VALUE), nowrap=True, margin_bottom=0)
        val["properties"]["width"] = length(28)
        cell = group(f"stat-award-{idx}-cell", {
            "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
            "align-items": keyword("center"), "width": length(58), "margin-bottom": length(6),
        }, [ic, val])
        if idx >= len(AWARDS) - FLAG_AWARDS:
            doc.bind(f"stat-award-{idx}-cell.display", f"stat-award-{idx}-cell", "display", _sel(_s("mp.stat.flag_mode"), "flex", "none"))
        aw_cells.append(cell)
    aw_grid = group("stat-aw-grid", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                     "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-bottom": length(8)}, aw_cells)

    parts = [st_name, kds_row, acc_head, acc_grid, aw_head, aw_grid]
    if plates:
        for verb, key in (("mpMute", "mp.mute"), ("mpFriend", "mp.friend")):
            player_action(doc, verb)
            nm = key.split(".")[1]
            steps = [{"op": "setState", "values": {"card.client": _s("mp.stat.client"), "card.identity": _s("mp.stat.identity")}},
                     {"op": "action", "action": verb}]
            parts.append(_mp_action_card(doc, f"players-{nm}", key, f"players_{nm}", steps, context_state="mp.stat.identity"))
    if match_awards:
        for idx in range(3):
            doc.state[f"mp.stat.match_award{idx}"] = {"type": "string", "initial": ""}
            aw = _bound_label(doc, f"stat-ma-{idx}", f"mp.stat.match_award{idx}", face="marine", size=15, line=20,
                              tint=rgb(VALUE), margin_bottom=4)
            aw["properties"]["display"] = keyword("none")
            doc.bind(f"stat-ma-{idx}.display", f"stat-ma-{idx}", "display", _sel(_ne(_s(f"mp.stat.match_award{idx}"), ""), "block", "none"))
            parts.append(aw)
    return touch_card("players-stats-card", theme, parts, margin_bottom=10)


# --------------------------------------------------------- 1. Create Server

def touch_createserver() -> dict:
    """Dedicated 1:1 physical-dp Create Server screen built inside touch_geometry()
    with touch_subpage(): 5 category hub (Map Selection, Match, Rules, Modifiers,
    Server), full setting/revert/visibility parity, touch tooltips, sticky Create
    Server + Reset to Defaults footer, and touch Ban List & Reset modals."""
    from retained_create_server import (
        CAPTURE_TYPES, CHOICES, CONTROL_TYPES, CREATE_TABS, DUEL_TYPES,
        FRAG_TYPES, HEADINGS, MAP_ROWS, MAPCYCLE_BYTES, MOTD_BYTES,
        NAME_BYTES, PASSWORDS, ROUND_TYPES, SETTINGS, TEAM_TYPES,
        TOURNEY_TYPES, WAVE_TYPES, among, link_row, lock_unless, password_row,
        revert_mark, setting_action, show_when, text_row,
    )
    from retained_mp_menus import match_number_row, value_row

    theme = MARINE_THEME
    doc = Document("openq4.createserver")
    for verb, cmd in (("back", "createBack"), ("createMap", "createMap"), ("createStart", "createStart"),
                      ("createName", "createName"), ("createRevert", "createRevert"),
                      ("createResetDefaults", "createResetDefaults"), ("mapsNewer", "createMapsNewer"),
                      ("mapsOlder", "createMapsOlder"), ("createMotd", "createMotd"),
                      ("createMapCycle", "createMapCycle"), ("createBanList", "createBanList")):
        doc.session(verb, cmd)
    doc.state.update({
        "create.gametype": {"type": "number", "initial": 0},
        "create.map_count": {"type": "number", "initial": 0},
        "create.map_first": {"type": "number", "initial": 0},
        "create.map_selected": {"type": "number", "initial": -1},
        "create.pick": {"type": "number", "initial": -1},
        "create.shot": {"type": "string", "initial": ""},
        "create.name": {"type": "string", "initial": ""},
        "create.motd": {"type": "string", "initial": ""},
        "create.mapcycle": {"type": "string", "initial": ""},
        "create.revert": {"type": "string", "initial": ""},
        "create.any_modified": {"type": "boolean", "initial": False},
    })

    sizes = Sizes(None)
    tl = doc.timelines.items

    # --- Category 0: MAP SELECTION ---
    shot = picture("create-shot", "", {
        "position": keyword("relative"), "display": keyword("block"),
        "width": length(100, "%"), "height": length(156), "background-color": colour([0, 0, 0, 0.6]),
    }, fit="fill")
    doc.bind("create-shot.image", "create-shot", "image", _s("create.shot"))
    shot_card = touch_card("create-shot-card", theme, [shot], pad_x=10, pad_y=10, margin_bottom=10)
    shot_card["properties"]["width"] = length(ROW_W_DP)

    m_newer = button(sizes, tl, "maps-newer", "#str_231127", {"action": "mapsNewer"}, width=ROW_W_DP, theme=theme, font_size=14, pad_y=12)
    m_newer["properties"]["display"] = keyword("none")
    doc.bind("maps-newer.display", "maps-newer", "display", _sel({"op": ">", "args": [_s("create.map_first"), 0]}, "block", "none"))
    map_cards = []
    for idx in range(MAP_ROWS):
        ident, key = f"map-{idx}", f"create.map{idx}"
        doc.state[key] = {"type": "string", "initial": ""}
        chosen = {"op": "+", "args": [_s("create.map_first"), idx]}
        ev = f"mapRow{idx}"
        doc.events[ev] = [
            {"op": "if", "condition": _eq(_s("create.map_selected"), chosen),
             "then": [{"op": "focus", "control": "create_start"}],
             "else": [{"op": "setState", "values": {"create.pick": idx}}, {"op": "action", "action": "createMap"}]}
        ]
        nm = _bound_label(doc, f"{ident}-name", key, size=15, line=20, tint=list(theme.text), nowrap=True, margin_bottom=0)
        mc = touch_list_card(doc, ident, PLACEHOLDER, {"event": ev}, [nm], theme=theme,
                             selected=_eq(_s("create.map_selected"), chosen), min_h=48, margin_bottom=6)
        mc["properties"]["width"] = length(ROW_W_DP)
        doc.bind(f"{ident}.display", ident, "display", _sel({"op": "<", "args": [chosen, _s("create.map_count")]}, "block", "none"))
        map_cards.append(mc)
    m_older = button(sizes, tl, "maps-older", "#str_231128", {"action": "mapsOlder"}, width=ROW_W_DP, theme=theme, font_size=14, pad_y=12)
    m_older["properties"]["display"] = keyword("none")
    doc.bind("maps-older.display", "maps-older", "display",
             _sel({"op": "<", "args": [{"op": "+", "args": [_s("create.map_first"), MAP_ROWS]}, _s("create.map_count")]}, "block", "none"))
    map_col = [shot_card, m_newer, *map_cards, m_older]

    # --- Categories 1..4: MATCH, RULES, MODIFIERS, SERVER ---
    width, value_x, row_h = ROW_W_DP, 168.0, ROW_H_DP
    by_id = {}
    by_state = {}
    controls = {}
    with touch_geometry():
        for state, verb, label_key, kind, minimum, maximum, message in SETTINGS:
            key = f"create.{state}"
            doc.state[key] = {"type": "boolean", "initial": False} if kind == "toggle" else {"type": "number", "initial": minimum}
            action = setting_action(doc, verb, "number" if kind in ("slider", "slider_entry") else kind)
            ident = f"create-{state}"
            if kind in ("slider", "slider_entry"):
                # Plain full-width touch slider (no cramped desktop numeric entry box).
                parts = [value_row(doc, ident, label_key, "slider", width, value_x, value=_s(key), action=action,
                                   slider=(minimum, maximum, 1, 0), row_h=row_h, placement="screen", wrap=True)]
            elif kind == "number":
                parts = [match_number_row(doc, ident, label_key, width, value_x, value=_s(key), action=action,
                                          maximum=maximum, message=message, minimum=minimum, row_h=row_h)]
            elif kind == "toggle":
                parts = [value_row(doc, ident, label_key, "toggle", width, value_x, value=_s(key), action=action,
                                   row_h=row_h, wrap=True)]
            else:
                names, values = CHOICES[state]
                entries = [(names[i], v) if isinstance(names, tuple) else ((names, i), v) for i, v in enumerate(values)]
                parts = [value_row(doc, ident, label_key, "choice", width, value_x, value=_s(key), action=action,
                                   entries=entries, row_h=row_h, placement="screen", wrap=True)]
            node = revert_mark(doc, parts, ident, state, width, row_h)
            by_id[ident] = node
            by_state[state] = node
            controls[state] = ident

        doc.events["nameEntered"] = [{"op": "action", "action": "createName"}]
        by_id["create-name"] = revert_mark(doc, [text_row(doc, "create-name", "#str_200052", width, value_x, "create.name",
                                                          "nameEntered", NAME_BYTES, row_h, color_escapes=True)], "create-name", "name", width, row_h)
        for pw in PASSWORDS:
            by_id[f"create-{pw[0]}"] = revert_mark(doc, [password_row(doc, *pw, width, value_x, row_h)],
                                                   f"create-{pw[0]}", pw[0], width, row_h)
        doc.events["motdEntered"] = [{"op": "action", "action": "createMotd"}]
        by_id["create-motd"] = revert_mark(doc, [text_row(doc, "create-motd", "#str_233826", width, value_x, "create.motd",
                                                          "motdEntered", MOTD_BYTES, row_h, allow_empty=True, color_escapes=True)], "create-motd", "motd", width, row_h)
        doc.events["mapCycleEntered"] = [{"op": "action", "action": "createMapCycle"}]
        mapcycle = revert_mark(doc, [text_row(doc, "create-mapcycle", "#str_200072", width, value_x, "create.mapcycle",
                                              "mapCycleEntered", MAPCYCLE_BYTES, row_h, allow_empty=True)], "create-mapcycle", "mapcycle", width, row_h)
        by_id["create-mapcycle"] = mapcycle
        doc.events["banListOpen"] = [{"op": "action", "action": "createBanList"}, {"op": "call", "event": "banModalShow"}]
        by_id["create-banlist"] = link_row(doc, "create-banlist", "#str_233845", width, row_h, "banListOpen")

        # Exact game-type visibility & dependency rules from retained_create_server.py
        team, tourney = among(TEAM_TYPES), among(TOURNEY_TYPES)
        for state, types in (("fraglimit", FRAG_TYPES), ("capturelimit", CAPTURE_TYPES), ("controltime", CONTROL_TYPES)):
            show_when(doc, by_state[state], among(types))
        show_when(doc, by_state["tourneylimit"], tourney)
        show_when(doc, by_state["roundlimit"], among(ROUND_TYPES))
        show_when(doc, by_state["roundtime"], among(ROUND_TYPES))
        for state in ("hordewaves", "hordestartwave", "hordedifficulty", "hordelives", "hordeawakening"):
            show_when(doc, by_state[state], among(WAVE_TYPES))
        lock_unless(doc, controls["matchtype"], _not(among(WAVE_TYPES)))
        show_when(doc, mapcycle, _eq(_s("create.maprotation"), 3))
        for state in ("autobalance", "shuffle", "teamdamage", "teamlock", "forfeit", "pausedisconnect"):
            lock_unless(doc, controls[state], team)
        sides = among(TEAM_TYPES + DUEL_TYPES)
        lock_unless(doc, controls["timeouts"], sides)
        lock_unless(doc, controls["timeoutlength"], _and(sides, {"op": ">", "args": [_s("create.timeouts"), 0]}))
        lock_unless(doc, controls["readyshare"], _and(_s("create.warmup"), _s("create.ready")))
        lock_unless(doc, controls["ownerautojoin"], _and(
            _not(_s("create.dedicated")),
            _or(_s("create.autojoin"), _not(_s("create.spectators"))),
        ))
        for state in ("spectatorchat", "casteraccess"):
            lock_unless(doc, controls[state], _s("create.spectators"))
        for state in ("votepercent", "votelimit", "spectatorvote"):
            lock_unless(doc, controls[state], _s("create.voting"))
        using = _s("create.usepass")
        lock_unless(doc, "create-password", using)
        doc.bind("create-password-viewport.display", "create-password-viewport", "display", _sel(using, "block", "none"))
        lock_unless(doc, "create-grapple", _eq(_s("create.ruleset"), 1))
        lock_unless(doc, "create-spectatorlock", _s("create.spectators"))
        not_ig = _not(_s("create.instagib"))
        free_lo = _and(not_ig, _eq(_s("create.weaponarena"), 0))
        for ident in ("create-weaponstay", "create-buying", "create-frenzy"):
            lock_unless(doc, ident, free_lo)
        for ident in ("create-vampiric", "create-weaponarena", "create-powerups"):
            lock_unless(doc, ident, not_ig)
        lock_unless(doc, "create-quadhog", _and(not_ig, _eq(_s("create.gametype"), 0)))

    tabs = [("maps", "#str_200050", [map_col])]
    for tab_name, tab_key, idents in CREATE_TABS:
        col = []
        for ident in idents:
            if ident in HEADINGS:
                col.append((ident, HEADINGS[ident]))
            else:
                col.append(by_id[ident])
        tabs.append((tab_name, tab_key, [col]))

    # Footer: Reset to Defaults + primary Create Server
    reset_btn = button(sizes, tl, "create_reset", "#str_233993", {"event": "resetModalShow"},
                       theme=theme, font_size=14, pad_y=12, margin_bottom=0)
    reset_btn["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(130), "margin-right": length(8)})
    doc.bind("create_reset.enabled", "create_reset", "enabled", _s("create.any_modified"))
    start_btn = button(sizes, tl, "create_start", "#str_200026", {"action": "createStart"},
                       theme=theme, primary=True, font_size=15, pad_y=12, margin_bottom=0)
    start_btn["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(150)})
    f_rule = vector("create-footer-rule", {**absolute(left=0, top=0, right=0, height=1.5)}, [
        path("r", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.75)), 1.5))])
    footer = group("create-footer", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "row-gap": length(8), "width": length(100, "%"), "box-sizing": keyword("border-box"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP),
        "padding-top": length(FOOTER_PAD_DP), "padding-bottom": length(FOOTER_PAD_DP),
        "flex-shrink": number(0), "background-color": colour(list(theme.header_bg)),
    }, [f_rule, reset_btn, start_btn])

    bans = _touch_ban_modal(doc, prefix="create")
    reset_modal = touch_modal(doc, "resetModal", "#str_233993", body_key="#str_233994",
                              yes_key="#str_233993", yes_event="resetDefaultsConfirmed", no_key="#str_200168", theme=theme)
    doc.events["resetDefaultsConfirmed"] = [{"op": "call", "event": "resetModalHide"}, {"op": "action", "action": "createResetDefaults"}]
    doc.events["resetModalHidden"].append({
        "op": "if", "condition": _not(_s("create.any_modified")), "then": [{"op": "focus", "control": "create_start"}],
    })
    return touch_subpage(doc, "create", "#str_200026", tabs, overlays=[bans, reset_modal],
                         back_id="create_back", back_command="createBack", footer=[footer], theme=theme)


# ----------------------------------------------------------- 2. MP Welcome

def touch_mp_welcome() -> dict:
    """Dedicated 1:1 physical-dp In-Match Welcome overlay."""
    from retained_create_server import text_row
    from retained_mp_menus import (
        ARENAS_KEY, BAND_TINTS, CLAN_BYTES, CROSSHAIRS, DISCONNECT_BODY,
        LEADERS_KEY, LEAVE_SERVER, MAIN_MENU, MODEL_VERBS, NAME_BYTES,
        PLAYERS_KEY, SETTINGS_PLATES, VERB_SPECTATE, WELCOME_TABS, backdrop,
        faction_mark, model_entries, value_row,
    )
    theme = MARINE_THEME
    doc = Document("openq4.mp_welcome")
    doc.state.update({
        "card.tab": {"type": "number", "initial": 0},
        "card.leaving": {"type": "number", "initial": -1},
        "card.stock_page": {"type": "number", "initial": -1},
        "card.released": {"type": "boolean", "initial": False},
        "card.welcome_action": {"type": "number", "initial": -1},
        "reduced_motion": {"type": "boolean", "initial": False, "cvar": "ui_retainedReducedMotion"},
        "mp.welcome.title": {"type": "string", "initial": ""},
        "mp.welcome.players": {"type": "string", "initial": ""},
        "mp.clock": {"type": "string", "initial": ""},
        "mp.welcome.match": {"type": "string", "initial": ""},
        "mp.welcome.state": {"type": "string", "initial": ""},
        "mp.welcome.limit": {"type": "string", "initial": ""},
        "mp.welcome.team_mode": {"type": "boolean", "initial": False},
        "mp.welcome.arena_count": {"type": "number", "initial": 0},
        **{f"mp.welcome.team{t}.{p}": {"type": "string", "initial": ""} for t in range(2) for p in ("score", "count", "flag")},
        **{f"mp.welcome.leader{r}.{p}": {"type": "string", "initial": ""} for r in range(3) for p in ("name", "score")},
        **{f"mp.welcome.arena{a}": {"type": "string", "initial": ""} for a in range(4)},
        "mp.settings.name": {"type": "string", "initial": ""},
        "mp.settings.clan": {"type": "string", "initial": ""},
        "mp.settings.name_edit": {"type": "string", "initial": ""},
        "mp.settings.clan_edit": {"type": "string", "initial": ""},
        "mp.crosshair": {"type": "number", "initial": 0},
        "mp.crosshair_image": {"type": "string", "initial": ""},
    })
    for verb in ("mpClose", "mpMainMenu", "mpDisconnect", "mpStockPage", "mpWelcomeAction",
                 "mpSettingsName", "mpSettingsClan", *(v for v, _ in SETTINGS_PLATES)):
        doc.session(verb, verb)
    doc.actions["mpCrosshair"] = {"operation": "session.menuValue", "input": "number",
                                  "arguments": {"command": "mpCrosshair", "value": {"input": "value"}}}

    sizes = Sizes(None)
    tl = doc.timelines.items

    # --- Tab 0: JOIN ---
    j_match = _bound_label(doc, "join-match", "mp.welcome.match", face="marine", size=17, line=22, tint=list(theme.text), margin_bottom=4)
    j_facts = group("join-facts", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-bottom": length(4),
    }, [
        _bound_label(doc, "join-state", "mp.welcome.state", size=13, line=18, tint=list(theme.text), margin_bottom=0),
        _bound_label(doc, "join-clock", "mp.clock", size=14, line=18, tint=rgb(VALUE), margin_bottom=0),
        _bound_label(doc, "join-limit", "mp.welcome.limit", size=13, line=18, tint=list(theme.text_dim), margin_bottom=0),
    ])
    for child in j_facts["children"]:
        child["properties"].update({"width": keyword("auto"), "margin-right": length(12)})
    facts_card = touch_card("join-facts-card", theme, [j_match, j_facts], margin_bottom=10)

    team_steps = lambda slot: [{"op": "setState", "values": {"card.welcome_action": slot}}, {"op": "action", "action": "mpWelcomeAction"}]
    team_cards = []
    for team in range(2):
        ident, key = f"join-slot-{team}", f"mp.join{team}"
        for name, kind in (("shown", "boolean"), ("available", "boolean"), ("label", "string"), ("reason", "string"), ("detail", "string")):
            doc.state[f"{key}.{name}"] = {"type": kind, "initial": False if kind == "boolean" else ""}
        mark = faction_mark(f"{ident}-mark", team, 0, 0, 18)
        mark["properties"].update({"position": keyword("relative"), "margin-right": length(8), "flex-shrink": number(0)})
        t_lbl = _bound_label(doc, f"{ident}-label", f"{key}.label", face="marine", size=16, line=22, tint=[1, 1, 1, 0.96], nowrap=True, margin_bottom=0)
        t_lbl["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0)})
        t_sc = _bound_label(doc, f"{ident}-score", f"mp.welcome.team{team}.score", size=18, line=22, tint=rgb(VALUE), nowrap=True, margin_bottom=0, align="right")
        t_sc["properties"].update({"width": keyword("auto"), "flex-shrink": number(0), "margin-left": length(8)})
        band = group(f"{ident}-band", {
            "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
            "align-items": keyword("center"), "width": length(100, "%"), "padding-left": length(8), "padding-right": length(8),
            "padding-top": length(4), "padding-bottom": length(4), "box-sizing": keyword("border-box"),
            "background-color": colour(rgb(BAND_TINTS[team], 0.48)), "margin-bottom": length(6),
            "pointer-events": keyword("none"),
        }, [mark, t_lbl, t_sc])
        cnt = _kv_row(doc, f"{ident}-cnt", PLAYERS_KEY, f"mp.welcome.team{team}.count", theme)
        flg = _bound_label(doc, f"{ident}-flag", f"mp.welcome.team{team}.flag", size=13, line=17, tint=list(theme.text_dim), margin_bottom=2)
        rsn = _bound_label(doc, f"{ident}-reason", f"{key}.reason", size=12, line=16, tint=rgb(ERROR), margin_bottom=0)
        rsn["properties"]["display"] = keyword("none")
        doc.bind(f"{ident}-reason.display", f"{ident}-reason", "display", _sel(_not(_s(f"{key}.available")), "block", "none"))
        ev = f"join_slot_{team}"
        doc.events[ev] = [{"op": "if", "condition": _s(f"{key}.available"), "then": team_steps(team)}]
        c = touch_list_card(doc, ident, PLACEHOLDER, {"event": ev}, [band, cnt, flg, rsn], theme=theme, min_h=88, margin_bottom=8)
        doc.bind(f"{ident}.display", ident, "display", _sel(_s(f"{key}.shown"), "block", "none"))
        doc.bind(f"{ident}.opacity", ident, "opacity", _sel(_s(f"{key}.available"), 1, 0.55))
        team_cards.append(c)
    auto_join = _mp_action_card(doc, "join-slot-2", "mp.join2", "join_slot_2", team_steps(2), primary=True)
    spec_join = _mp_action_card(doc, "join-slot-3", "mp.join3", "join_slot_3", team_steps(3))
    teams_grp = group("join-teams", {"position": keyword("relative"), "display": keyword("none"), "width": length(100, "%")},
                      [*team_cards, auto_join, spec_join])
    doc.bind("join-teams.display", "join-teams", "display", _sel(_s("mp.welcome.team_mode"), "block", "none"))

    # Solo / Tourney view
    lead_rows = [heading(sizes, "join-lead-h", LEADERS_KEY, theme=theme, size=14)]
    for rk in range(3):
        lr = group(f"join-l-{rk}", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                    "width": length(100, "%"), "margin-bottom": length(4)}, [
            _bound_label(doc, f"join-l-{rk}-n", f"mp.welcome.leader{rk}.name", size=14, line=18, tint=list(theme.text), nowrap=True, margin_bottom=0),
            _bound_label(doc, f"join-l-{rk}-s", f"mp.welcome.leader{rk}.score", size=14, line=18, tint=rgb(VALUE), nowrap=True, margin_bottom=0, align="right"),
        ])
        lr["children"][0]["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0)})
        lr["children"][1]["properties"].update({"width": length(50), "flex-shrink": number(0)})
        lead_rows.append(lr)
    lead_card = touch_card("join-leaders", theme, lead_rows, margin_bottom=10)
    arena_rows = [heading(sizes, "join-ar-h", ARENAS_KEY, theme=theme, size=14)] + [
        _bound_label(doc, f"join-ar-{a}", f"mp.welcome.arena{a}", size=13, line=18, tint=list(theme.text), margin_bottom=2) for a in range(4)
    ]
    arena_card = touch_card("join-arenas", theme, arena_rows, display="none", margin_bottom=10)
    tourney = {"op": ">", "args": [_s("mp.welcome.arena_count"), 0]}
    doc.bind("join-arenas.display", "join-arenas", "display", _sel(tourney, "block", "none"))
    doc.bind("join-leaders.display", "join-leaders", "display", _sel(tourney, "none", "block"))
    solo_plates = [_mp_action_card(doc, f"join-solo-{s}", f"mp.join{s}", f"join_solo_{s}", team_steps(s), primary=(s == 0)) for s in range(2)]
    solo_grp = group("join-solo", {"position": keyword("relative"), "display": keyword("none"), "width": length(100, "%")},
                     [lead_card, arena_card, *solo_plates])
    doc.bind("join-solo.display", "join-solo", "display", _sel(_s("mp.welcome.team_mode"), "none", "block"))
    page_join = [facts_card, teams_grp, solo_grp]

    # --- Tab 1: SERVER ---
    page_server = _touch_server_info(doc)

    # --- Tab 2: PLAYERS ---
    roster_nodes, _ = _touch_player_roster(doc, "players", interactive=False)
    page_players = roster_nodes

    # --- Tab 3: SETTINGS ---
    w_rows = []
    with touch_geometry():
        for ident, key, state, verb, mx, empty in (
            ("settings-name", "#str_200219", "mp.settings.name_edit", "mpSettingsName", NAME_BYTES, False),
            ("settings-clan", "#str_200220", "mp.settings.clan_edit", "mpSettingsClan", CLAN_BYTES, True),
        ):
            ev = f"{ident.replace('-', '_')}_entered"
            doc.events[ev] = [{"op": "action", "action": verb}]
            w_rows.append(text_row(doc, ident, key, ROW_W_DP, 148.0, state, ev, mx, ROW_H_DP, allow_empty=empty, color_escapes=True))
        m_entries, m_cnt = model_entries(doc, 0)
        w_rows.append(value_row(doc, "settings-model", "#str_200221", "choice", ROW_W_DP, 148.0,
                                value=_s("mp.model0"), action=MODEL_VERBS[0], entries=m_entries, count=m_cnt,
                                row_h=ROW_H_DP, placement="screen", wrap=True))
        w_rows.append(_touch_rail_swatches(doc, "settings-rail", "mp.settings.rail", "card.rail", "mpRail"))
        w_rows.append(value_row(doc, "settings-crosshair", "#str_200307", "slider", ROW_W_DP, 148.0,
                                value=_s("mp.crosshair"), action="mpCrosshair", slider=(0, CROSSHAIRS, 1, 0),
                                row_h=ROW_H_DP, wrap=True))
    for r in w_rows:
        r["properties"].update({"margin-bottom": length(8), "max-width": length(100, "%")})
        _centre_sliders(r)
    xh_img = picture("settings-xh-img", "", {"position": keyword("relative"), "display": keyword("none"),
                                             "width": length(32), "height": length(32), "margin-bottom": length(8)}, fit="contain")
    doc.bind("settings-xh-img.image", "settings-xh-img", "image", _s("mp.crosshair_image"))
    doc.bind("settings-xh-img.display", "settings-xh-img", "display", _sel({"op": ">", "args": [_s("mp.crosshair"), 0]}, "block", "none"))
    handoffs = [button(sizes, tl, f"settings-{v}", k, {"action": v}, theme=theme, chevron="right") for v, k in SETTINGS_PLATES]
    page_settings = [*w_rows, xh_img, *handoffs]

    # Assemble tabs
    pages_data = [("join", page_join), ("server", page_server), ("players", page_players), ("settings", page_settings)]
    tab_chips = []
    page_groups = []
    for idx, (ident, key, _win) in enumerate(WELCOME_TABS):
        tab_chips.append(touch_chip(doc, f"tab-{ident}", key, {"event": f"tab_{ident}"}, theme=theme, active=_eq(_s("card.tab"), idx)))
    for idx, (ident, children) in enumerate(pages_data):
        pg = group(f"page-{ident}", {"position": keyword("relative"), "display": keyword("block" if idx == 0 else "none"),
                                     "width": length(100, "%")}, children)
        doc.bind(f"page-{ident}.display", f"page-{ident}", "display", _sel(_eq(_s("card.tab"), idx), "block", "none"))
        page_groups.append(pg)

    # Header + tab bar + footer
    spec_btn = button(sizes, tl, "welcome_spectate", VERB_SPECTATE, {"action": "mpClose"},
                      width="auto", theme=theme, font_size=13, line_height=18, pad_y=11, nowrap=True, margin_bottom=0)
    spec_btn["properties"].update({"margin-left": length(8), "min-width": length(114)})
    w_title = _bound_label(doc, "header-title", "mp.welcome.title", face="marine", size=17, line=22, tint=list(theme.text), nowrap=True, margin_bottom=0)
    w_players = _bound_label(doc, "header-players", "mp.welcome.players", size=12, line=16, tint=list(theme.text_dim), nowrap=True, margin_bottom=0)
    h_txt = group("welcome-htxt", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("column"),
                                   "flex-grow": number(1), "min-width": length(0)}, [w_title, w_players])
    h_rule = vector("welcome-hrule", {**absolute(left=0, bottom=0, right=0, height=1.5)}, [
        path("r", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.75)), 1.5))])
    header = group("welcome-header", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "align-items": keyword("center"), "width": length(100, "%"), "min-height": length(HEADER_DP),
        "padding-left": length(12), "padding-right": length(10), "padding-top": length(6), "padding-bottom": length(6),
        "box-sizing": keyword("border-box"), "flex-shrink": number(0), "background-color": colour(list(theme.header_bg)),
    }, [h_rule, h_txt, spec_btn])
    tab_bar = group("welcome-tabs", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "width": length(100, "%"), "box-sizing": keyword("border-box"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP), "padding-top": length(8), "padding-bottom": length(2),
        "flex-shrink": number(0), "background-color": colour([0.015, 0.02, 0.012, 0.90]),
    }, tab_chips)

    mm_btn = button(sizes, tl, "prompt-mainmenu", MAIN_MENU, {"action": "mpMainMenu"}, theme=theme, font_size=13, pad_y=11, margin_bottom=0)
    lv_btn = button(sizes, tl, "prompt-leave", LEAVE_SERVER, {"event": "leaveModalShow"}, theme=theme, font_size=13, pad_y=11, margin_bottom=0)
    mm_btn["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "margin-right": length(8)})
    lv_btn["properties"].update({"width": keyword("auto"), "flex-grow": number(1)})
    f_rule = vector("welcome-frule", {**absolute(left=0, top=0, right=0, height=1.5)}, [
        path("r", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.75)), 1.5))])
    footer = group("welcome-footer", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "width": length(100, "%"), "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP),
        "padding-top": length(8), "padding-bottom": length(8), "box-sizing": keyword("border-box"),
        "flex-shrink": number(0), "background-color": colour(list(theme.header_bg)),
    }, [f_rule, mm_btn, lv_btn])

    inner = group("welcome-col", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(620), "max-width": length(100, "%"),
        "margin-left": keyword("auto"), "margin-right": keyword("auto"),
    }, page_groups)
    scroll = group("welcome-scroll", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "flex-grow": number(1), "min-height": length(0), "overflow": keyword("auto"), "box-sizing": keyword("border-box"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP), "padding-top": length(10), "padding-bottom": length(20),
    }, [inner])
    card = group("card", {**FULL, "display": keyword("flex"), "flex-direction": keyword("column"), "opacity": number(0)},
                 [header, tab_bar, scroll, footer])
    leave_modal = touch_modal(doc, "leaveModal", LEAVE_SERVER, body_key=DISCONNECT_BODY,
                              yes_key=LEAVE_SERVER, yes_action="mpDisconnect", no_key="#str_200168", theme=theme)
    chrome = group("chrome", {**FULL, "display": keyword("block")}, [card, leave_modal])
    doc.bind("chrome.display", "chrome", "display", _sel(_s("card.released"), "none", "block"))

    focus = [
        [{"op": "if", "condition": _s("mp.welcome.team_mode"), "then": [{"op": "focus", "control": "join-slot-2"}],
          "else": [{"op": "focus", "control": "join-solo-0"}]}],
        [{"op": "focus", "control": "tab-server"}],
        [{"op": "focus", "control": "tab-players"}],
        [{"op": "focus", "control": "settings-name"}],
    ]
    _mp_overlay_motion(doc, WELCOME_TABS, focus)
    return _finish(doc, group("screen", {
        **FULL, "font-family": font(theme.face), "font-size": length(16), "color": colour(list(theme.text)),
    }, [*backdrop(doc), chrome]))


# ----------------------------------------------------------- 3. MP Escape

def touch_mp_escape() -> dict:
    """Dedicated 1:1 physical-dp In-Match Escape menu covering all 8 tabs
    (Team, Players, Vote, Match, Settings, Voice, Server, Admin) cleanly on
    360 dp phones and tablets."""
    from retained_create_server import text_row
    from retained_mp_admin import (
        ACTIONS as ADMIN_ACTIONS, APPLY as ADMIN_APPLY, BAN_CHOICES,
        COMMAND_BYTES, CONFIRMED as ADMIN_CONFIRMED, CONSOLE_LINES,
        PASSWORD_BYTES, PASSWORD_HEADING, PASSWORD_LABEL, PLAYERS as ADMIN_PLAYERS,
        ROWS as ADMIN_ROWS, SECTION_KEYS as ADMIN_SEC_KEYS, SECTIONS as ADMIN_SECTIONS,
        VIEW_BANS,
    )
    from retained_mp_menus import (
        APPEARANCE_ROWS, CLAN_BYTES, DISCONNECT, DISCONNECT_BODY, ESCAPE_TABS,
        HUD_HEADING, MAIN_MENU, MATCH_ACTIONS, MATCH_BALLOT_TARGET,
        MATCH_CONFIRM_TITLE, MATCH_EVIDENCE_HEAD, MATCH_EVIDENCE_ROWS,
        MATCH_FOLLOW, MATCH_HISTORY_ROWS, MATCH_LISTS, MATCH_MAP_POOL_HEAD,
        MATCH_PROFILE_HEAD, MATCH_PROFILE_ROWS, MATCH_PROPOSAL_ACTIONS,
        MATCH_PROPOSAL_ROWS, MATCH_RECENT_HEAD, MATCH_REFEREE,
        MATCH_REFRESH, MATCH_REPLACEMENT_ROWS, MATCH_REPLACEMENTS_HEAD,
        MATCH_ROLE, MATCH_ROLES, MATCH_RULE_ACTIONS, MATCH_RULE_ROWS,
        MATCH_RULE_VALUE_MAX, MATCH_RULE_VALUE_MESSAGE, MATCH_RULES_HEAD,
        MATCH_SCOPES, MATCH_SECTION_KEYS, MATCH_SECTIONS, MATCH_SERIES_ACTIONS,
        MATCH_SERIES_FORMAT, MATCH_SERIES_MAP_ROWS, MATCH_SERIES_PROFILES,
        MATCH_SIGN_IN, MATCH_SIGN_OUT, MATCH_STAGED_HEAD, MATCH_STATUS_ACTIONS,
        MATCH_STATUS_LINES, MATCH_TEAM_ACTIONS, MATCH_TEAM_ROWS,
        MATCH_TEAMS_HEAD, MATCH_VALUE, MATCH_WAITING, MODEL_VERBS,
        MP_AUDIO_HEADING, MP_AUDIO_ROWS, MP_MARINE, MP_NEUTRAL, MP_SPECTATOR,
        MP_STROGG, NAME_BYTES, OUTLINE_WIDTHS, REFEREE_BYTES, SETTINGS_PLATES,
        SETTINGS_SECTIONS, SPECTATING_HEADING, TEAM_SLOTS, VERB_RESUME,
        VOTE_CALL, VOTE_LINES, VOTE_LOCKED, VOTE_NONE, VOTE_NONE_RUNNING,
        VOTE_NO_ONE, VOTE_ROWS, VOTE_RUNNING, backdrop, cvar_state,
        match_modal_id, match_op, match_number_row, model_entries,
        setting_action, value_row,
    )
    from retained_player_setup import HUD_ROWS, hud_rows, weapon_order_link

    theme = MARINE_THEME
    doc = Document("openq4.mp_escape")
    doc.state.update({
        "card.tab": {"type": "number", "initial": 0},
        "card.leaving": {"type": "number", "initial": -1},
        "card.stock_page": {"type": "number", "initial": -1},
        "card.released": {"type": "boolean", "initial": False},
        "card.team_action": {"type": "number", "initial": -1},
        "card.settings_section": {"type": "number", "initial": 0},
        "card.match_section": {"type": "number", "initial": 0},
        "card.match_op": {"type": "number", "initial": -1},
        "card.match_list": {"type": "number", "initial": -1},
        "card.match_row": {"type": "number", "initial": -1},
        "card.referee_credential": {"type": "string", "initial": ""},
        "card.admin_section": {"type": "number", "initial": 0},
        "card.admin_row": {"type": "number", "initial": -1},
        "card.admin_ban_pick": {"type": "number", "initial": -1},
        "card.admin.password": {"type": "string", "initial": ""},
        "card.admin.command": {"type": "string", "initial": ""},
        "card.admin_client": {"type": "number", "initial": -1},
        "card.admin_identity": {"type": "string", "initial": ""},
        "card.admin_confirm_client": {"type": "number", "initial": -1},
        "card.admin_confirm_identity": {"type": "string", "initial": ""},
        "card.admin_confirm_name": {"type": "string", "initial": ""},
        "reduced_motion": {"type": "boolean", "initial": False, "cvar": "ui_retainedReducedMotion"},
        "ui.numberDraftsPending": {"type": "boolean", "initial": False},
        "mp.title": {"type": "string", "initial": ""},
        "mp.mode": {"type": "string", "initial": ""},
        "mp.clock": {"type": "string", "initial": ""},
        "mp.score": {"type": "string", "initial": ""},
        "mp.team.band": {"type": "string", "initial": ""},
        "mp.team.band_color": {"type": "number", "initial": 3},
        "mp.team.band_score": {"type": "string", "initial": ""},
        "mp.team.band_detail": {"type": "string", "initial": ""},
        **{f"mp.chat{i}": {"type": "string", "initial": ""} for i in range(3)},
    })
    for verb in ("mpClose", "mpMainMenu", "mpDisconnect", "mpStockPage", "mpTeamAction",
                 "mpVoteYes", "mpVoteNo", "mpCallVote", "mpMatch", "mpMatchSelect", "mpRefereeLogin",
                 "mpSettingsName", "mpSettingsClan", "mpSettingsPreferences",
                 "mpAdminPass", "mpAdminBans", "mpAdminConsole", ADMIN_APPLY[1],
                 "mpAdminBanPick", "mpAdminUnban", *(v for v, _ in SETTINGS_PLATES)):
        doc.session(verb, verb)
    for verb in ("mpAdminSelect", *(v for _n, v in ADMIN_ACTIONS)):
        pref = "card.admin_" if verb == "mpAdminSelect" else "mp.admin."
        doc.actions[verb] = {"operation": "session.menu", "arguments": {
            "command": verb, "client": _s(pref + "client"), "identity": _s(pref + "identity")}}
    doc.actions["adminEditField"] = {"operation": "ui.numberDrafts.focus", "arguments": {}}

    sizes = Sizes(None)
    tl = doc.timelines.items

    # --- 0. TEAM ---
    band_colors = (MP_MARINE, MP_STROGG, MP_SPECTATOR, MP_NEUTRAL)
    tb_title = _bound_label(doc, "team-band-title", "mp.team.band", face="marine", size=17, line=24, tint=[1, 1, 1, 0.96], nowrap=True, margin_bottom=0)
    tb_title["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0)})
    tb_score = _bound_label(doc, "team-band-score", "mp.team.band_score", size=17, line=24, tint=rgb(VALUE), nowrap=True, margin_bottom=0, align="right")
    tb_score["properties"].update({"width": keyword("auto"), "flex-shrink": number(0), "margin-left": length(8)})
    tb_det = _bound_label(doc, "team-band-detail", "mp.team.band_detail", size=13, line=18, tint=list(theme.text_dim), margin_bottom=0)
    tb_row = group("team-band-row", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                     "align-items": keyword("center"), "width": length(100, "%"), "margin-bottom": length(4)},
                   [tb_title, tb_score])
    team_band_card = touch_card("team-band-card", theme, [tb_row, tb_det], margin_bottom=10)
    team_slots = [
        _mp_action_card(doc, f"team-slot-{i}", f"mp.action{i}", f"team_slot_{i}",
                        [{"op": "setState", "values": {"card.team_action": i}}, {"op": "action", "action": "mpTeamAction"}],
                        primary=(i == 0))
        for i in range(TEAM_SLOTS)
    ]
    chat_lines = [_bound_label(doc, f"team-chat-{i}", f"mp.chat{i}", size=13, line=18, tint=list(theme.text_dim), margin_bottom=2) for i in range(3)]
    chat_card = touch_card("team-chat-card", theme, chat_lines, pad_x=12, pad_y=8, margin_bottom=0)
    page_team = [team_band_card, *team_slots, chat_card]

    # --- 1. PLAYERS ---
    p_roster, p_focus = _touch_player_roster(doc, "players", interactive=True)
    p_stats = _touch_player_stats_card(doc, plates=True)
    page_players = [p_stats, *p_roster]

    # --- 2. VOTE ---
    doc.state.update({
        "mp.vote.running": {"type": "boolean", "initial": False},
        "mp.vote.caller": {"type": "string", "initial": ""},
        "mp.vote.time": {"type": "string", "initial": ""},
        "mp.vote.tally": {"type": "string", "initial": ""},
        "mp.vote.line_count": {"type": "number", "initial": 0},
        **{f"mp.vote.line{i}": {"type": "string", "initial": ""} for i in range(VOTE_LINES)},
        "mp.vote.locked": {"type": "boolean", "initial": False},
    })
    v_run = _s("mp.vote.running")
    v_none = label("vote-none", VOTE_NONE_RUNNING, {"position": keyword("relative"), "display": keyword("block"),
                                                    **typeface("lowpixel", 14, 19, list(theme.text_dim)), "margin-bottom": length(8)})
    doc.bind("vote-none.display", "vote-none", "display", _sel(v_run, "none", "block"))
    v_lines = [_bound_label(doc, "vote-caller", "mp.vote.caller", size=14, line=18, tint=list(theme.text_dim), margin_bottom=3)]
    for ln in range(VOTE_LINES):
        nd = _bound_label(doc, f"vote-line-{ln}", f"mp.vote.line{ln}", size=14, line=18, tint=list(theme.text), margin_bottom=2)
        nd["properties"]["display"] = keyword("none")
        doc.bind(f"vote-line-{ln}.display", f"vote-line-{ln}", "display", _sel(_and(v_run, {"op": "<", "args": [ln, _s("mp.vote.line_count")]}), "block", "none"))
        v_lines.append(nd)
    v_lines += [
        _bound_label(doc, "vote-time", "mp.vote.time", size=14, line=18, tint=rgb(VALUE), margin_bottom=2),
        _bound_label(doc, "vote-tally", "mp.vote.tally", size=14, line=18, tint=list(theme.text), margin_bottom=8),
    ]
    v_live = group("vote-live", {"position": keyword("relative"), "display": keyword("none"), "width": length(100, "%")}, v_lines)
    doc.bind("vote-live.display", "vote-live", "display", _sel(v_run, "block", "none"))
    v_yes = _mp_action_card(doc, "vote-yes", "mp.vote.yes", "vote_yes", [{"op": "action", "action": "mpVoteYes"}], primary=True)
    v_no = _mp_action_card(doc, "vote-no", "mp.vote.no", "vote_no", [{"op": "action", "action": "mpVoteNo"}])
    running_card = touch_card("vote-running-card", theme, [heading(sizes, "vote-h-run", VOTE_RUNNING, theme=theme, size=14), v_none, v_live, v_yes, v_no], margin_bottom=10)

    v_rows = []
    with touch_geometry():
        for key, verb, label_key, control in VOTE_ROWS:
            kind = control[0]
            st_key = f"mp.vote.{key}"
            boolean = kind == "toggle"
            doc.state.update({
                f"{st_key}.row_shown": {"type": "boolean", "initial": False},
                f"{st_key}.row_allowed": {"type": "boolean", "initial": True},
                st_key: {"type": "boolean", "initial": False} if boolean else {"type": "number", "initial": -1 if kind in ("choice", "list") else 0},
            })
            doc.actions[verb] = {"operation": "session.menuValue", "input": "boolean" if boolean else "number",
                                 "arguments": {"command": verb, "value": {"input": "value"}}}
            entries, cnt, sl = None, None, None
            if kind == "list":
                entries = [((control[1], opt), opt) for opt in range(control[2])]
                kind = "choice"
            elif kind == "choice":
                for slot in range(control[1]):
                    doc.state[f"{st_key}{slot}"] = {"type": "string", "initial": ""}
                doc.state[f"{st_key}_count"] = {"type": "number", "initial": 0}
                lead = [(VOTE_NO_ONE, -1)] if key == "kick" else [(VOTE_NONE, -1)] if key in ("arena", "preset") else []
                entries = lead + [(_s(f"{st_key}{slot}"), slot) for slot in range(control[1])]
                cnt = _s(f"{st_key}_count")
            elif kind == "slider":
                sl = (*control[1:], 0)
            row = value_row(doc, f"vote-row-{key}", label_key, kind, ROW_W_DP, 164.0, value=_s(st_key), action=verb,
                            entries=entries, count=cnt, slider=sl, allowed=_s(f"{st_key}.row_allowed"),
                            shown=_s(f"{st_key}.row_shown"), row_h=ROW_H_DP, placement="screen", wrap=True)
            if key == "kick":
                doc.state["mp.vote.kick_catalog"] = {"type": "string", "initial": ""}
                row["control"]["context"] = _s("mp.vote.kick_catalog")
                doc.actions[verb]["arguments"]["catalog"] = _s("mp.vote.kick_catalog")
            row["properties"].update({"margin-bottom": length(6), "max-width": length(100, "%")})
            _centre_sliders(row)
            doc.bind(f"vote-row-{key}.enabled", f"vote-row-{key}", "enabled",
                     _and(_s(f"{st_key}.row_allowed"), {"op": ">", "args": [_s(f"{st_key}_count"), 0]})
                     if control[0] == "choice" and key != "kick" else _s(f"{st_key}.row_allowed"))
            v_rows.append(row)
    v_locked = label("vote-locked", VOTE_LOCKED, {"position": keyword("relative"), "display": keyword("none"),
                                                  **typeface("lowpixel", 13, 18, rgb(ERROR)), "margin-bottom": length(6)})
    doc.bind("vote-locked.display", "vote-locked", "display", _sel(_s("mp.vote.locked"), "block", "none"))
    v_call = _mp_action_card(doc, "vote-call", "mp.vote.call", "vote_call", [{"op": "action", "action": "mpCallVote"}], primary=True)
    call_card = touch_card("vote-call-card", theme, [heading(sizes, "vote-h-call", VOTE_CALL, theme=theme, size=14), v_locked, *v_rows, v_call], margin_bottom=0)
    page_vote = [running_card, call_card]

    # --- 3. MATCH CONTROL ---
    doc.state.update({
        "mp.match.available": {"type": "boolean", "initial": False},
        "mp.match.phase": {"type": "string", "initial": ""},
        "mp.match.result": {"type": "string", "initial": ""},
        "mp.match.follow": {"type": "boolean", "initial": False},
        "mp.match.side.shown": {"type": "boolean", "initial": False},
        "mp.match.side.label": {"type": "string", "initial": ""},
        **{f"mp.match.status{i}": {"type": "string", "initial": ""} for i in range(MATCH_STATUS_LINES)},
        **{f"mp.match.side{s}.{f}": {"type": k, "initial": False if k == "boolean" else ""}
           for s in range(2) for f, k in (("label", "string"), ("available", "boolean"), ("selected", "boolean"))},
        "mp.match.role": {"type": "number", "initial": 1},
        "mp.match.proposal.global": {"type": "string", "initial": ""},
        "mp.match.proposal.side": {"type": "string", "initial": ""},
        "mp.match.scope": {"type": "number", "initial": 0},
        "mp.match.rules.summary": {"type": "string", "initial": ""},
        "mp.match.rules.staged": {"type": "string", "initial": ""},
        "mp.match.rule_value": {"type": "number", "initial": 0},
        "mp.match.series.summary": {"type": "string", "initial": ""},
        "mp.match.series_profile": {"type": "number", "initial": 0},
        "mp.match.evidence.summary": {"type": "string", "initial": ""},
    })
    for verb, cmd in (("mpMatchRole", "mpMatchRole"), ("mpMatchScope", "mpMatchScope"),
                      ("mpMatchRuleValue", "mpMatchRuleValue"), ("mpMatchSeriesProfile", "mpMatchSeriesProfile")):
        doc.actions[verb] = {"operation": "session.menuValue", "input": "number",
                             "arguments": {"command": cmd, "value": {"input": "value"}}}

    match_modals = []
    for name, _token, _acc, body in MATCH_ACTIONS:
        if body is None:
            continue
        mid = match_modal_id(name)
        doc.events[f"{mid}Yes"] = [*match_op("confirm"), {"op": "call", "event": f"{mid}Hide"}]
        doc.events[f"{mid}No"] = [*match_op("cancel_confirm"), {"op": "call", "event": f"{mid}Hide"}]
        match_modals.append(touch_modal(doc, mid, MATCH_CONFIRM_TITLE, body_key=body,
                                        yes_key="#str_200246", yes_event=f"{mid}Yes",
                                        no_key="#str_200247", no_event=f"{mid}No", theme=theme))

    def m_action_cards(actions: tuple) -> list:
        out = []
        for name, token, _acc, body in actions:
            steps = match_op(token) + ([{"op": "call", "event": f"{match_modal_id(name)}Show"}] if body else [])
            out.append(_mp_action_card(doc, f"match-{name.replace('_', '-')}", f"mp.match.op.{name}", f"match_{name}", steps))
        return out

    def m_list_cards(key: str, count: int, cols: int = 2) -> list:
        selectable = key in MATCH_LISTS
        doc.state.update({
            f"mp.match.{key}.count": {"type": "number", "initial": 0},
            f"mp.match.{key}.more": {"type": "boolean", "initial": False},
            f"mp.match.{key}.selected": {"type": "number", "initial": -1},
        })
        out = []
        for row in range(count):
            ident, st = f"match-{key.replace('_', '-')}-{row}", f"mp.match.{key}{row}"
            for f_i in range(max(cols, 3)):
                doc.state[f"{st}.c{f_i}"] = {"type": "string", "initial": ""}
            if key == "team":
                doc.state.update({f"{st}.kind": {"type": "number", "initial": -1}, f"{st}.side": {"type": "number", "initial": -1}})
            c0 = _bound_label(doc, f"{ident}-c0", f"{st}.c0", size=14, line=18, tint=list(theme.text), nowrap=True, margin_bottom=2)
            parts = [c0]
            if cols > 1:
                parts.append(_bound_label(doc, f"{ident}-c1", f"{st}.c1", size=12, line=16, tint=list(theme.text_dim), nowrap=True, margin_bottom=0))
            ev = f"match_{key}_{row}"
            doc.events[ev] = ([{"op": "setState", "values": {"card.match_list": MATCH_LISTS.index(key), "card.match_row": row}},
                               {"op": "action", "action": "mpMatchSelect"}] if selectable else [])
            card = touch_list_card(doc, ident, PLACEHOLDER, {"event": ev}, parts, theme=theme,
                                   selected=_eq(_s(f"mp.match.{key}.selected"), row) if selectable else None,
                                   min_h=46, margin_bottom=5)
            doc.bind(f"{ident}.display", ident, "display", _sel({"op": "<", "args": [row, _s(f"mp.match.{key}.count")]}, "block", "none"))
            out.append(card)
        return out

    m_sec_chips = []
    for pos, (sec, key) in enumerate(zip(MATCH_SECTIONS, MATCH_SECTION_KEYS)):
        ev = f"match_section_{sec}"
        doc.events[ev] = [{"op": "setState", "values": {"card.match_section": pos}}, {"op": "focus", "control": f"match-tab-{sec}"}]
        m_sec_chips.append(touch_chip(doc, f"match-tab-{sec}", key, {"event": ev}, theme=theme, active=_eq(_s("card.match_section"), pos)))
    m_strip = group("match-strip", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                    "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-bottom": length(8)}, m_sec_chips)

    # Match Status section
    m_phase = _bound_label(doc, "match-phase", "mp.match.phase", face="marine", size=16, line=22, tint=list(theme.text), margin_bottom=4)
    m_st_lines = [_bound_label(doc, f"match-status-{i}", f"mp.match.status{i}", size=13, line=18, tint=list(theme.text_dim), margin_bottom=2)
                  for i in range(MATCH_STATUS_LINES)]
    for i in range(MATCH_STATUS_LINES):
        doc.bind(f"match-status-{i}.display", f"match-status-{i}", "display", _sel(_ne(_s(f"mp.match.status{i}"), ""), "block", "none"))
    m_side_chips = []
    for s_idx in range(2):
        ev = f"match_side_{s_idx}"
        doc.events[ev] = [{"op": "if", "condition": _s(f"mp.match.side{s_idx}.available"),
                           "then": match_op("action_side_a" if s_idx == 0 else "action_side_b")}]
        ch = touch_chip(doc, f"match-side-{s_idx}", PLACEHOLDER, {"event": ev}, theme=theme, active=_s(f"mp.match.side{s_idx}.selected"))
        doc.bind(f"match-side-{s_idx}-label.text", f"match-side-{s_idx}-label", "text", _s(f"mp.match.side{s_idx}.label"))
        m_side_chips.append(ch)
    m_side_box = group("match-side", {"position": keyword("relative"), "display": keyword("none"), "flex-direction": keyword("row"),
                                      "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-top": length(6)}, m_side_chips)
    doc.bind("match-side.display", "match-side", "display", _sel(_s("mp.match.side.shown"), "flex", "none"))

    # Referee login/logout
    for opk in ("mp.match.op.referee_login", "mp.match.op.referee_logout"):
        for f, k in (("shown", "boolean"), ("available", "boolean"), ("label", "string"), ("reason", "string"), ("detail", "string")):
            doc.state[f"{opk}.{f}"] = {"type": k, "initial": False if k == "boolean" else ""}
    doc.events["match_referee_entered"] = [{"op": "if", "condition": _s("mp.match.op.referee_login.available"),
                                            "then": [{"op": "action", "action": "mpRefereeLogin"}]}]
    doc.events["match_referee_logout"] = [{"op": "if", "condition": _s("mp.match.op.referee_logout.available"),
                                           "then": match_op("referee_logout")}]
    with touch_geometry():
        ref_in = text_row(doc, "match-referee-login", MATCH_REFEREE, ROW_W_DP, 130.0, "card.referee_credential",
                          "match_referee_entered", REFEREE_BYTES, ROW_H_DP, allow_empty=True, masked=True)
        ref_in["properties"].update({"display": keyword("none"), "margin-top": length(6), "max-width": length(100, "%")})
        doc.bind("match-referee-login.display", "match-referee-login", "display", _sel(_s("mp.match.op.referee_login.shown"), "block", "none"))
    ref_out = button(sizes, tl, "match-referee-logout", MATCH_SIGN_OUT, {"event": "match_referee_logout"}, theme=theme, font_size=14, pad_y=11)
    ref_out["properties"]["display"] = keyword("none")
    doc.bind("match-referee-logout.display", "match-referee-logout", "display", _sel(_s("mp.match.op.referee_logout.shown"), "block", "none"))
    m_follow_chips = []
    for nm, tok, key in MATCH_FOLLOW:
        ev = f"match_follow_{nm}"
        doc.events[ev] = match_op(tok)
        m_follow_chips.append(touch_chip(doc, f"match-follow-{nm}", key, {"event": ev}, theme=theme))
    m_follow = group("match-follow", {"position": keyword("relative"), "display": keyword("none"), "flex-direction": keyword("row"),
                                      "flex-wrap": keyword("wrap"), "margin-top": length(6)}, m_follow_chips)
    doc.bind("match-follow.display", "match-follow", "display", _sel(_s("mp.match.follow"), "flex", "none"))
    m_res = _bound_label(doc, "match-result", "mp.match.result", size=13, line=18, tint=rgb(VALUE), margin_bottom=6)

    with touch_geometry():
        m_role = value_row(doc, "match-role", MATCH_ROLE, "choice", ROW_W_DP, 150.0, value=_s("mp.match.role"),
                           action="mpMatchRole", entries=list(MATCH_ROLES), row_h=ROW_H_DP, placement="screen", wrap=True)
        m_scope = value_row(doc, "match-scope", MATCH_BALLOT_TARGET, "choice", ROW_W_DP, 150.0, value=_s("mp.match.scope"),
                            action="mpMatchScope", entries=list(MATCH_SCOPES), row_h=ROW_H_DP, placement="screen", wrap=True)
        m_rule_val = match_number_row(doc, "match-rule-value", MATCH_VALUE, ROW_W_DP, 150.0, value=_s("mp.match.rule_value"),
                                      action="mpMatchRuleValue", maximum=MATCH_RULE_VALUE_MAX, message=MATCH_RULE_VALUE_MESSAGE, row_h=ROW_H_DP)
        m_ser_fmt = value_row(doc, "match-series-format", MATCH_SERIES_FORMAT, "choice", ROW_W_DP, 150.0,
                              value=_s("mp.match.series_profile"), action="mpMatchSeriesProfile",
                              entries=list(MATCH_SERIES_PROFILES), row_h=ROW_H_DP, placement="screen", wrap=True)
        for nd in (m_role, m_scope, m_rule_val, m_ser_fmt):
            nd["properties"].update({"margin-bottom": length(8), "max-width": length(100, "%")})

    doc.events["match_evidence_refresh"] = match_op("refresh")
    m_sections_nodes = []
    sec_bodies = [
        ("status", [touch_card("match-status-card", theme, [m_phase, *m_st_lines, m_side_box, ref_in, ref_out, m_follow], margin_bottom=10),
                    *m_action_cards(MATCH_STATUS_ACTIONS), m_res]),
        ("teams", [heading(sizes, "m-t-h", MATCH_TEAMS_HEAD, theme=theme, size=14), *m_list_cards("team", MATCH_TEAM_ROWS),
                   heading(sizes, "m-r-h", MATCH_REPLACEMENTS_HEAD, theme=theme, size=14), *m_list_cards("replacement", MATCH_REPLACEMENT_ROWS, 1),
                   m_role, *m_action_cards(MATCH_TEAM_ACTIONS)]),
        ("proposals", [_bound_label(doc, "m-prop-g", "mp.match.proposal.global", size=14, line=18, tint=list(theme.text), margin_bottom=4),
                       _bound_label(doc, "m-prop-s", "mp.match.proposal.side", size=14, line=18, tint=list(theme.text_dim), margin_bottom=8),
                       m_scope, *m_action_cards(MATCH_PROPOSAL_ACTIONS[1:]), *m_list_cards("proposal", MATCH_PROPOSAL_ROWS),
                       *m_action_cards(MATCH_PROPOSAL_ACTIONS[:1])]),
        ("rules", [_bound_label(doc, "m-rules-sum", "mp.match.rules.summary", size=14, line=18, tint=list(theme.text), margin_bottom=6),
                   heading(sizes, "m-pr-h", MATCH_PROFILE_HEAD, theme=theme, size=14), *m_list_cards("profile", MATCH_PROFILE_ROWS, 1),
                   heading(sizes, "m-ru-h", MATCH_RULES_HEAD, theme=theme, size=14), *m_list_cards("rule", MATCH_RULE_ROWS),
                   m_rule_val, _bound_label(doc, "m-rules-st", "mp.match.rules.staged", size=13, line=18, tint=rgb(VALUE), margin_bottom=6),
                   *m_action_cards(MATCH_RULE_ACTIONS)]),
        ("series", [_bound_label(doc, "m-ser-sum", "mp.match.series.summary", size=14, line=18, tint=list(theme.text), margin_bottom=6),
                    heading(sizes, "m-mp-h", MATCH_MAP_POOL_HEAD, theme=theme, size=14), *m_list_cards("series_map", MATCH_SERIES_MAP_ROWS),
                    *m_list_cards("series_history", MATCH_HISTORY_ROWS), m_ser_fmt, *m_action_cards(MATCH_SERIES_ACTIONS)]),
        ("evidence", [heading(sizes, "m-ev-h", MATCH_EVIDENCE_HEAD, theme=theme, size=14),
                      _bound_label(doc, "m-ev-sum", "mp.match.evidence.summary", size=14, line=19, tint=list(theme.text), margin_bottom=8),
                      heading(sizes, "m-rec-h", MATCH_RECENT_HEAD, theme=theme, size=14), *m_list_cards("evidence", MATCH_EVIDENCE_ROWS, 1),
                      button(sizes, tl, "match-evidence-refresh", MATCH_REFRESH, {"event": "match_evidence_refresh"}, theme=theme, margin_bottom=0)]),
    ]
    for pos, (sec, body) in enumerate(sec_bodies):
        grp = group(f"match-section-{sec}", {"position": keyword("relative"), "display": keyword("block" if pos == 0 else "none"),
                                             "width": length(100, "%")}, body)
        doc.bind(f"match-section-{sec}.display", f"match-section-{sec}", "display", _sel(_eq(_s("card.match_section"), pos), "block", "none"))
        m_sections_nodes.append(grp)
    m_wait = touch_card("match-waiting", theme, [label("match-w-t", MATCH_WAITING, {"position": keyword("relative"), "display": keyword("block"),
                                                                                    **typeface("lowpixel", 15, 20, list(theme.text_dim))})])
    m_live = group("match-live", {"position": keyword("relative"), "display": keyword("none"), "width": length(100, "%")},
                   [m_strip, *m_sections_nodes])
    doc.bind("match-live.display", "match-live", "display", _sel(_s("mp.match.available"), "block", "none"))
    doc.bind("match-waiting.display", "match-waiting", "display", _sel(_s("mp.match.available"), "none", "block"))
    page_match = [m_wait, m_live]

    # --- 4. SETTINGS ---
    s_chips = []
    for pos, (sec, key) in enumerate(SETTINGS_SECTIONS):
        ev = f"settings_section_{sec}"
        doc.events[ev] = [{"op": "setState", "values": {"card.settings_section": pos}}, {"op": "focus", "control": f"settings-tab-{sec}"}]
        s_chips.append(touch_chip(doc, f"settings-tab-{sec}", key, {"event": ev}, theme=theme, active=_eq(_s("card.settings_section"), pos)))
    s_strip = group("settings-strip", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                       "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-bottom": length(8)}, s_chips)

    doc.state.update({"mp.settings.name": {"type": "string", "initial": ""}, "mp.settings.clan": {"type": "string", "initial": ""},
                      "mp.settings.name_edit": {"type": "string", "initial": ""}, "mp.settings.clan_edit": {"type": "string", "initial": ""}})
    with touch_geometry():
        s_player = []
        for ident, key, state, verb, mx, empty in (
            ("settings-name", "#str_200219", "mp.settings.name_edit", "mpSettingsName", NAME_BYTES, False),
            ("settings-clan", "#str_200220", "mp.settings.clan_edit", "mpSettingsClan", CLAN_BYTES, True),
        ):
            ev = f"{ident.replace('-', '_')}_entered"
            doc.events[ev] = [{"op": "action", "action": verb}]
            s_player.append(text_row(doc, ident, key, ROW_W_DP, 148.0, state, ev, mx, ROW_H_DP, allow_empty=empty, color_escapes=True))
        m_en, m_cnt = model_entries(doc, 0)
        s_player.append(value_row(doc, "settings-model", "#str_200221", "choice", ROW_W_DP, 148.0, value=_s("mp.model0"),
                                  action=MODEL_VERBS[0], entries=m_en, count=m_cnt, row_h=ROW_H_DP, placement="screen", wrap=True))
        s_player.append(_touch_rail_swatches(doc, "settings-rail", "mp.settings.rail", "card.rail", "mpRail"))
        s_player.append(value_row(doc, "settings-handicap", "#str_223001", "slider", ROW_W_DP, 148.0,
                                  value=cvar_state(doc, "ui_handicap", "number"), action=setting_action(doc, "ui_handicap", "number"),
                                  slider=(1, 100, 1, 0), row_h=ROW_H_DP, wrap=True))
        for r in s_player:
            r["properties"].update({"margin-bottom": length(8), "max-width": length(100, "%")})
            _centre_sliders(r)
        s_player += [button(sizes, tl, f"settings-{v}", k, {"action": v}, theme=theme, chevron="right")
                     for v, k in (*SETTINGS_PLATES, ("mpSettingsPreferences", "#str_234000"))]

        # Appearance (stacked cleanly: Opponents section, then Teammates section in team modes)
        m_opp, m_opp_c = model_entries(doc, 1)
        m_tm, m_tm_c = model_entries(doc, 2)
        team_mode = _s("mp.model2.row_shown")
        s_app = [heading(sizes, "s-app-opp", "#str_42037", theme=theme, size=14),
                 value_row(doc, "settings-row-0-opponents", "#str_41204", "choice", ROW_W_DP, 152.0,
                           value=_s("mp.model1"), action=MODEL_VERBS[1], entries=m_opp, count=m_opp_c, row_h=ROW_H_DP, placement="screen", wrap=True)]
        for i, (lk, c_opp, _c_tm, opts_k, vals) in enumerate(APPEARANCE_ROWS, start=1):
            s_app.append(value_row(doc, f"settings-row-{i}-opponents", lk, "choice", ROW_W_DP, 152.0,
                                   value=cvar_state(doc, c_opp, "string"), action=setting_action(doc, c_opp, "string"),
                                   entries=[((opts_k, o), v) for o, v in enumerate(vals)], row_h=ROW_H_DP, placement="screen", wrap=True))
        s_app.append(value_row(doc, "settings-outline-width", "#str_41211", "choice", ROW_W_DP, 152.0,
                               value=cvar_state(doc, "cl_player_outline_width", "string"),
                               action=setting_action(doc, "cl_player_outline_width", "string"),
                               entries=[(("#str_41214", o), v) for o, v in enumerate(OUTLINE_WIDTHS)], row_h=ROW_H_DP, placement="screen", wrap=True))
        tm_rows = [heading(sizes, "s-app-tm", "#str_42038", theme=theme, size=14),
                   value_row(doc, "settings-row-0-teammates", "#str_41204", "choice", ROW_W_DP, 152.0,
                             value=_s("mp.model2"), action=MODEL_VERBS[2], entries=m_tm, count=m_tm_c, row_h=ROW_H_DP, placement="screen", wrap=True)]
        for i, (lk, _c_opp, c_tm, opts_k, vals) in enumerate(APPEARANCE_ROWS, start=1):
            tm_rows.append(value_row(doc, f"settings-row-{i}-teammates", lk, "choice", ROW_W_DP, 152.0,
                                     value=cvar_state(doc, c_tm, "string"), action=setting_action(doc, c_tm, "string"),
                                     entries=[((opts_k, o), v) for o, v in enumerate(vals)], row_h=ROW_H_DP, placement="screen", wrap=True))
        for r in s_app + tm_rows:
            r["properties"].update({"margin-bottom": length(8), "max-width": length(100, "%")})
        tm_grp = group("settings-tm-grp", {"position": keyword("relative"), "display": keyword("none"), "width": length(100, "%")}, tm_rows)
        doc.bind("settings-tm-grp.display", "settings-tm-grp", "display", _sel(team_mode, "block", "none"))
        s_app.append(tm_grp)

        # HUD + Weapon Order
        s_hud = [heading(sizes, "s-hud-h", HUD_HEADING, theme=theme, size=14),
                 *hud_rows(doc, ROW_W_DP, 160.0, ROW_H_DP, "settings-hud", placement="screen", rows=HUD_ROWS),
                 weapon_order_link(doc, "settings-weaponorder", ROW_W_DP, ROW_H_DP)]
        for r in s_hud:
            r["properties"].update({"margin-bottom": length(8), "max-width": length(100, "%")})
            _centre_sliders(r)

        # Audio
        s_aud = [heading(sizes, "s-aud-h", MP_AUDIO_HEADING, theme=theme, size=14),
                 *hud_rows(doc, ROW_W_DP, 160.0, ROW_H_DP, "settings-audio", placement="screen", rows=MP_AUDIO_ROWS)]
        for r in s_aud:
            r["properties"].update({"margin-bottom": length(8), "max-width": length(100, "%")})
            _centre_sliders(r)

    s_sec_nodes = []
    for pos, (sec, body) in enumerate((("player", s_player), ("appearance", s_app), ("hud", s_hud), ("audio", s_aud))):
        grp = group(f"settings-section-{sec}", {"position": keyword("relative"), "display": keyword("block" if pos == 0 else "none"),
                                                "width": length(100, "%")}, body)
        doc.bind(f"settings-section-{sec}.display", f"settings-section-{sec}", "display", _sel(_eq(_s("card.settings_section"), pos), "block", "none"))
        s_sec_nodes.append(grp)
    page_settings = [s_strip, *s_sec_nodes]

    # --- 5. VOICE ---
    consent = cvar_state(doc, "s_voiceChatCapture", "boolean")
    with touch_geometry():
        v_ctrl = [
            value_row(doc, "voice-capture", "#str_231301", "toggle", ROW_W_DP, 175.0, value=consent, action=setting_action(doc, "s_voiceChatCapture", "boolean"), row_h=ROW_H_DP, wrap=True),
            value_row(doc, "voice-send", "#str_201017", "toggle", ROW_W_DP, 175.0, value=cvar_state(doc, "s_voiceChatSend", "boolean"), action=setting_action(doc, "s_voiceChatSend", "boolean"), row_h=ROW_H_DP, wrap=True),
            value_row(doc, "voice-receive", "#str_201018", "toggle", ROW_W_DP, 175.0, value=cvar_state(doc, "s_voiceChatReceive", "boolean"), action=setting_action(doc, "s_voiceChatReceive", "boolean"), row_h=ROW_H_DP, wrap=True),
            value_row(doc, "voice-volume", "#str_201019", "slider", ROW_W_DP, 160.0, value=cvar_state(doc, "s_voiceVolume", "number"), action=setting_action(doc, "s_voiceVolume", "number"), slider=(0, 1, 0.05, 2), row_h=ROW_H_DP, wrap=True),
            value_row(doc, "voice-mic", "#str_201030", "slider", ROW_W_DP, 160.0, value=cvar_state(doc, "s_micInputLevel", "number"), action=setting_action(doc, "s_micInputLevel", "number"), slider=(0, 10, 0.5, 1), row_h=ROW_H_DP, wrap=True),
            value_row(doc, "voice-echo", "#str_201020", "toggle", ROW_W_DP, 175.0, value=cvar_state(doc, "s_voiceChatEcho", "boolean"), action=setting_action(doc, "s_voiceChatEcho", "boolean"), row_h=ROW_H_DP, wrap=True),
            value_row(doc, "voice-test", "#str_231307", "toggle", ROW_W_DP, 175.0, value=cvar_state(doc, "s_voiceChatTest", "boolean"), action=setting_action(doc, "s_voiceChatTest", "boolean"), allowed=consent, row_h=ROW_H_DP, wrap=True),
        ]
    for r in v_ctrl:
        r["properties"].update({"margin-bottom": length(8), "max-width": length(100, "%")})
        _centre_sliders(r)
    doc.bind("voice-test.enabled", "voice-test", "enabled", consent)
    vm_fill = group("voice-meter-fill", {"position": keyword("relative"), "display": keyword("block"), "height": length(8),
                                         "width": length(0, "%"), "background-color": colour(rgb(ORANGE))})
    doc.bind("voice-meter-fill.width", "voice-meter-fill", "width", {"op": "*", "args": [cvar_state(doc, "s_voiceChatLevel", "number"), 100]})
    vm_box = group("voice-meter", {"position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
                                   "height": length(8), "background-color": colour([1, 1, 1, 0.14]), "margin-bottom": length(8)}, [vm_fill])
    vst = cvar_state(doc, "s_voiceChatStatus", "number")
    vmsg = "#str_231306"
    for val, sk in ((1, "#str_231302"), (2, "#str_231303"), (3, "#str_231304"), (4, "#str_231305")):
        vmsg = _sel(_eq(vst, val), sk, vmsg)
    v_status = label("voice-status", "#str_231306", {"position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
                                                     **typeface("lowpixel", 14, 19, list(theme.text)), "white-space": keyword("normal")})
    doc.bind("voice-status.text", "voice-status", "text", vmsg)
    v_card = touch_card("voice-status-card", theme, [vm_box, v_status], margin_bottom=8)
    v_rebind = button(sizes, tl, "voice-controls", "#str_200083", {"action": "mpSettingsControls"}, theme=theme, chevron="right", margin_bottom=0)
    page_voice = [*v_ctrl, v_card, v_rebind]

    # --- 6. SERVER ---
    page_server = _touch_server_info(doc)

    # --- 7. ADMIN ---
    doc.state.update({
        "mp.admin.valid": {"type": "boolean", "initial": False},
        "mp.admin.checking": {"type": "boolean", "initial": False},
        "mp.admin.notice": {"type": "string", "initial": ""},
        "mp.admin.player.count": {"type": "number", "initial": 0},
        "mp.admin.player.selected": {"type": "number", "initial": -1},
        "mp.admin.client": {"type": "number", "initial": -1},
        "mp.admin.identity": {"type": "string", "initial": ""},
        **{f"mp.admin.console{i}": {"type": "string", "initial": ""} for i in range(CONSOLE_LINES)},
    })
    doc.events["admin_pass_entered"] = [{"op": "action", "action": "mpAdminPass"}]
    doc.events["admin_pass_accept"] = [
        {"op": "if", "condition": _s("ui.numberDraftsPending"),
         "then": [{"op": "action", "action": "adminEditField"}], "else": [{"op": "action", "action": "mpAdminPass"}]}
    ]
    with touch_geometry():
        apass = text_row(doc, "admin-password", PASSWORD_LABEL, ROW_W_DP, 130.0, "card.admin.password",
                         "admin_pass_entered", PASSWORD_BYTES, ROW_H_DP, allow_empty=True, masked=True)
        apass["properties"].update({"margin-bottom": length(10), "max-width": length(100, "%")})
    a_acc = button(sizes, tl, "admin-accept", "#str_200318", {"event": "admin_pass_accept"}, theme=theme, primary=True, margin_bottom=8)
    a_not = _bound_label(doc, "admin-notice", "mp.admin.notice", size=14, line=18, tint=rgb(ERROR), margin_bottom=0)
    a_gate = touch_card("admin-pass", theme, [heading(sizes, "a-p-h", PASSWORD_HEADING, theme=theme, size=15), apass, a_acc, a_not])
    doc.bind("admin-pass.display", "admin-pass", "display", _sel(_s("mp.admin.valid"), "none", "block"))

    a_chips = []
    for pos, (sec, key) in enumerate(zip(ADMIN_SECTIONS, ADMIN_SEC_KEYS)):
        ev = f"admin_section_{sec}"
        doc.events[ev] = [{"op": "setState", "values": {"card.admin_section": pos}}, {"op": "focus", "control": f"admin-tab-{sec}"}]
        a_chips.append(touch_chip(doc, f"admin-tab-{sec}", key, {"event": ev}, theme=theme, active=_eq(_s("card.admin_section"), pos)))
    a_strip = group("admin-strip", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                    "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-bottom": length(8)}, a_chips)

    # Admin Players
    a_plist = []
    for row in range(ADMIN_PLAYERS):
        ident, st = f"admin-player-{row}", f"mp.admin.player{row}"
        for f in ("c0", "c1", "identity"):
            doc.state[f"{st}.{f}"] = {"type": "string", "initial": ""}
        doc.state[f"{st}.client"] = {"type": "number", "initial": -1}
        ev = f"admin_player_{row}"
        doc.events[ev] = [{"op": "setState", "values": {"card.admin_row": row, "card.admin_client": _s(f"{st}.client"),
                                                        "card.admin_identity": _s(f"{st}.identity")}},
                          {"op": "action", "action": "mpAdminSelect"}]
        p0 = _bound_label(doc, f"{ident}-c0", f"{st}.c0", size=14, line=18, tint=list(theme.text), nowrap=True, margin_bottom=0)
        p1 = _bound_label(doc, f"{ident}-c1", f"{st}.c1", size=12, line=16, tint=list(theme.text_dim), nowrap=True, margin_bottom=0)
        pc = touch_list_card(doc, ident, PLACEHOLDER, {"event": ev, "context": _s(f"{st}.identity")}, [p0, p1], theme=theme,
                             selected=_eq(_s("mp.admin.player.selected"), row), min_h=46, margin_bottom=5)
        doc.bind(f"{ident}.display", ident, "display", _sel({"op": "<", "args": [row, _s("mp.admin.player.count")]}, "block", "none"))
        a_plist.append(pc)
    admin_modals = []
    a_act_cards = []
    for name, verb in ADMIN_ACTIONS:
        if name in ADMIN_CONFIRMED:
            mid = f"admin{name.title()}Modal"
            title_k, body_k = ADMIN_CONFIRMED[name]
            doc.events[f"admin_{name}_confirm"] = [{"op": "call", "event": f"{mid}Hide"}, {"op": "action", "action": verb}]
            cname = _bound_label(doc, f"{mid}-name", "card.admin_confirm_name", size=15, line=20, tint=rgb(ORANGE), margin_bottom=12)
            admin_modals.append(touch_modal(doc, mid, title_k, body_key=body_k, extra_contents=[cname],
                                            yes_key=title_k, yes_event=f"admin_{name}_confirm", no_key="#str_200168", theme=theme))
            steps = [{"op": "setState", "values": {"card.admin_confirm_client": _s("mp.admin.client"),
                                                   "card.admin_confirm_identity": _s("mp.admin.identity"),
                                                   "card.admin_confirm_name": _s(f"mp.admin.{name}.detail")}},
                     {"op": "call", "event": f"{mid}Show"}]
        else:
            steps = [{"op": "action", "action": verb}]
        a_act_cards.append(_mp_action_card(doc, f"admin-{name}", f"mp.admin.{name}", f"admin_{name}", steps, context_state="mp.admin.identity"))
    doc.events["admin_bans"] = [{"op": "action", "action": "mpAdminBans"}, {"op": "call", "event": "banModalShow"}]
    a_bans_btn = button(sizes, tl, "admin-bans", VIEW_BANS, {"event": "admin_bans"}, theme=theme, chevron="right")
    with touch_geometry():
        a_ban_rows = []
        for key, verb, lk, ok, cnt in BAN_CHOICES:
            st_k = f"mp.admin.{key}"
            doc.state[st_k] = {"type": "number", "initial": 0}
            doc.actions[verb] = {"operation": "session.menuValue", "input": "number",
                                 "arguments": {"command": verb, "value": {"input": "value"}}}
            r = value_row(doc, f"admin-row-{key.replace('_', '')}", lk, "choice", ROW_W_DP, 152.0, value=_s(st_k), action=verb,
                          entries=[((ok, o), o) for o in range(cnt)], row_h=ROW_H_DP, placement="screen", wrap=True)
            r["properties"].update({"margin-bottom": length(8), "max-width": length(100, "%")})
            a_ban_rows.append(r)

        # Admin Server
        a_srv_rows = []
        for key, verb, lk, control in ADMIN_ROWS:
            kind = control[0]
            st_k = f"mp.admin.{key}"
            boolean = kind == "toggle"
            doc.state.update({
                f"{st_k}.row_shown": {"type": "boolean", "initial": False},
                st_k: {"type": "boolean", "initial": False} if boolean else {"type": "number", "initial": -1 if kind == "choice" else 0},
            })
            doc.actions[verb] = {"operation": "session.menuValue", "input": "boolean" if boolean else "number",
                                 "arguments": {"command": verb, "value": {"input": "value"}}}
            entries, cnt, sl = None, None, None
            if kind == "choice":
                for slot in range(control[1]):
                    doc.state[f"{st_k}{slot}"] = {"type": "string", "initial": ""}
                doc.state[f"{st_k}_count"] = {"type": "number", "initial": 0}
                entries = [(_s(f"{st_k}{slot}"), slot) for slot in range(control[1])]
                cnt = _s(f"{st_k}_count")
            elif kind == "slider":
                sl = (*control[1:], 0)
            r = value_row(doc, f"admin-row-{key}", lk, kind, ROW_W_DP, 160.0, value=_s(st_k), action=verb,
                          entries=entries, count=cnt, slider=sl, shown=_s(f"{st_k}.row_shown"), row_h=ROW_H_DP, placement="screen", wrap=True)
            r["properties"].update({"margin-bottom": length(8), "max-width": length(100, "%")})
            _centre_sliders(r)
            a_srv_rows.append(r)
        a_cmd = text_row(doc, "admin-command", ADMIN_SEC_KEYS[2], ROW_W_DP, 20.0, "card.admin.command",
                         "admin_command_entered", COMMAND_BYTES, ROW_H_DP, allow_empty=True, caption=False)
        a_cmd["properties"].update({"width": length(100, "%"), "margin-top": length(8)})
    doc.events["admin_command_entered"] = [{"op": "action", "action": "mpAdminConsole"}]
    a_apply = _mp_action_card(doc, "admin-apply", f"mp.admin.{ADMIN_APPLY[0]}", "admin_apply",
                              [{"op": "action", "action": ADMIN_APPLY[1]}], primary=True)
    a_con_lines = [_bound_label(doc, f"admin-console-{i}", f"mp.admin.console{i}", size=12, line=16, tint=list(theme.text), margin_bottom=2)
                   for i in range(CONSOLE_LINES)]
    a_con_card = touch_card("admin-con-card", theme, [*a_con_lines, a_cmd], pad_x=10, pad_y=8, margin_bottom=0)

    a_secs = []
    for pos, (sec, body) in enumerate((("players", [*a_plist, *a_act_cards, a_bans_btn, *a_ban_rows]),
                                       ("server", [*a_srv_rows, a_apply]), ("console", [a_con_card]))):
        grp = group(f"admin-section-{sec}", {"position": keyword("relative"), "display": keyword("block" if pos == 0 else "none"),
                                             "width": length(100, "%")}, body)
        doc.bind(f"admin-section-{sec}.display", f"admin-section-{sec}", "display", _sel(_eq(_s("card.admin_section"), pos), "block", "none"))
        a_secs.append(grp)
    a_live = group("admin-live", {"position": keyword("relative"), "display": keyword("none"), "width": length(100, "%")}, [a_strip, *a_secs])
    doc.bind("admin-live.display", "admin-live", "display", _sel(_s("mp.admin.valid"), "block", "none"))
    page_admin = [a_gate, a_live]

    # Assemble all 8 tabs
    tab_chips, page_groups = [], []
    pages_map = [("team", page_team), ("players", page_players), ("vote", page_vote), ("match", page_match),
                 ("settings", page_settings), ("voice", page_voice), ("server", page_server), ("admin", page_admin)]
    for idx, (ident, key, _win) in enumerate(ESCAPE_TABS):
        tab_chips.append(touch_chip(doc, f"tab-{ident}", key, {"event": f"tab_{ident}"}, theme=theme, active=_eq(_s("card.tab"), idx)))
    for idx, (ident, children) in enumerate(pages_map):
        pg = group(f"page-{ident}", {"position": keyword("relative"), "display": keyword("block" if idx == 0 else "none"),
                                     "width": length(100, "%")}, children)
        doc.bind(f"page-{ident}.display", f"page-{ident}", "display", _sel(_eq(_s("card.tab"), idx), "block", "none"))
        page_groups.append(pg)

    # Header + tab bar + footer
    res_btn = button(sizes, tl, "escape_resume", VERB_RESUME, {"action": "mpClose"},
                     width="auto", theme=theme, primary=True, font_size=13, line_height=18, pad_y=11, nowrap=True, margin_bottom=0)
    res_btn["properties"].update({"margin-left": length(8), "min-width": length(110)})
    e_title = _bound_label(doc, "header-title", "mp.title", face="marine", size=16, line=20, tint=list(theme.text), nowrap=True, margin_bottom=0)
    e_meta = group("header-meta", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                   "flex-wrap": keyword("wrap")}, [
        _bound_label(doc, "header-mode", "mp.mode", size=12, line=16, tint=list(theme.text_dim), nowrap=True, margin_bottom=0),
        _bound_label(doc, "header-clock", "mp.clock", size=12, line=16, tint=rgb(VALUE), nowrap=True, margin_bottom=0),
        _bound_label(doc, "header-score", "mp.score", size=12, line=16, tint=list(theme.text), nowrap=True, margin_bottom=0),
    ])
    for ch in e_meta["children"]:
        ch["properties"].update({"width": keyword("auto"), "margin-right": length(8)})
    h_txt = group("escape-htxt", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("column"),
                                  "flex-grow": number(1), "min-width": length(0)}, [e_title, e_meta])
    h_rule = vector("escape-hrule", {**absolute(left=0, bottom=0, right=0, height=1.5)}, [
        path("r", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.75)), 1.5))])
    header = group("escape-header", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "align-items": keyword("center"), "width": length(100, "%"), "min-height": length(HEADER_DP),
        "padding-left": length(12), "padding-right": length(10), "padding-top": length(6), "padding-bottom": length(6),
        "box-sizing": keyword("border-box"), "flex-shrink": number(0), "background-color": colour(list(theme.header_bg)),
    }, [h_rule, h_txt, res_btn])
    tab_bar = group("escape-tabs", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "width": length(100, "%"), "box-sizing": keyword("border-box"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP), "padding-top": length(8), "padding-bottom": length(2),
        "flex-shrink": number(0), "background-color": colour([0.015, 0.02, 0.012, 0.90]),
    }, tab_chips)

    mm_btn = button(sizes, tl, "prompt-mainmenu", MAIN_MENU, {"action": "mpMainMenu"}, theme=theme, font_size=13, pad_y=11, margin_bottom=0)
    dc_btn = button(sizes, tl, "prompt-disconnect", DISCONNECT, {"event": "disconnectModalShow"}, theme=theme, font_size=13, pad_y=11, margin_bottom=0)
    mm_btn["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "margin-right": length(8)})
    dc_btn["properties"].update({"width": keyword("auto"), "flex-grow": number(1)})
    f_rule = vector("escape-frule", {**absolute(left=0, top=0, right=0, height=1.5)}, [
        path("r", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.75)), 1.5))])
    footer = group("escape-footer", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "width": length(100, "%"), "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP),
        "padding-top": length(8), "padding-bottom": length(8), "box-sizing": keyword("border-box"),
        "flex-shrink": number(0), "background-color": colour(list(theme.header_bg)),
    }, [f_rule, mm_btn, dc_btn])

    inner = group("escape-col", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(640), "max-width": length(100, "%"),
        "margin-left": keyword("auto"), "margin-right": keyword("auto"),
    }, page_groups)
    scroll = group("escape-scroll", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "flex-grow": number(1), "min-height": length(0), "overflow": keyword("auto"), "box-sizing": keyword("border-box"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP), "padding-top": length(10), "padding-bottom": length(20),
    }, [inner])
    card = group("card", {**FULL, "display": keyword("flex"), "flex-direction": keyword("column"), "opacity": number(0)},
                 [header, tab_bar, scroll, footer])

    dc_modal = touch_modal(doc, "disconnectModal", DISCONNECT, body_key=DISCONNECT_BODY,
                           yes_key=DISCONNECT, yes_action="mpDisconnect", no_key="#str_200168", theme=theme)
    ban_modal = _touch_ban_modal(doc, prefix="mp.admin", pick_key="card.admin_ban_pick",
                                 pick_verb="mpAdminBanPick", remove_verb="mpAdminUnban", details=True)
    wo_modal = _touch_weapon_order_modal(doc)
    chrome = group("chrome", {**FULL, "display": keyword("block")},
                   [card, dc_modal, ban_modal, wo_modal, *match_modals, *admin_modals])
    doc.bind("chrome.display", "chrome", "display", _sel(_s("card.released"), "none", "block"))

    focus = [
        [{"op": "focus", "control": "team-slot-0"}],
        [{"op": "focus", "control": "tab-players"}, *p_focus],
        [{"op": "focus", "control": "tab-vote"}],
        [*match_op("refresh"), {"op": "focus", "control": "tab-match"}],
        [{"op": "focus", "control": "settings-name"}],
        [{"op": "focus", "control": "voice-capture"}],
        [{"op": "focus", "control": "tab-server"}],
        [{"op": "if", "condition": _s("mp.admin.valid"), "then": [{"op": "focus", "control": "admin-tab-players"}],
          "else": [{"op": "focus", "control": "admin-password"}]}],
    ]
    _mp_overlay_motion(doc, ESCAPE_TABS, focus)
    return _finish(doc, group("screen", {
        **FULL, "font-family": font(theme.face), "font-size": length(16), "color": colour(list(theme.text)),
    }, [*backdrop(doc), chrome]))


# ------------------------------------------------------------ 4. MP Buy Menu

def touch_mp_buy() -> dict:
    """Dedicated 1:1 physical-dp In-Match Buy Menu: credits header, 4 category
    chips, scrollable 64 dp touch item cards with HUD SVG icon, price, owned/
    lock badge AND inline item description/reason (no hover required!)."""
    from retained_mp_buy import BUY_TABS, ICONS, MODS_EMPTY, catalog
    from retained_mp_menus import VERB_RESUME, backdrop
    theme = MARINE_THEME
    doc = Document("openq4.mp_buy")
    items = catalog()
    doc.state.update({
        "card.tab": {"type": "number", "initial": 0},
        "card.leaving": {"type": "number", "initial": -1},
        "card.released": {"type": "boolean", "initial": False},
        "reduced_motion": {"type": "boolean", "initial": False, "cvar": "ui_retainedReducedMotion"},
        "mp.buy.title": {"type": "string", "initial": ""},
        "mp.buy.rules": {"type": "string", "initial": ""},
        "mp.buy.credits": {"type": "string", "initial": ""},
    })
    doc.session("mpClose", "mpClose")
    sizes = Sizes(None)
    tl = doc.timelines.items

    tab_chips, page_groups, focus = [], [], []
    for idx, (ident, key, _win) in enumerate(BUY_TABS):
        tab_chips.append(touch_chip(doc, f"tab-{ident}", key, {"event": f"tab_{ident}"}, theme=theme, active=_eq(_s("card.tab"), idx)))
        doc.state[f"mp.buy.{ident}_count"] = {"type": "number", "initial": 0}
        cards = []
        first_focus: list = []
        for cat_idx, (item, page, _name) in enumerate(items):
            if page != ident:
                continue
            bk = f"mp.buy{cat_idx}"
            for nm, kind in (("shown", "boolean"), ("available", "boolean"), ("owned", "boolean"), ("dear", "boolean"),
                             ("label", "string"), ("price", "string"), ("reason", "string"), ("detail", "string")):
                doc.state[f"{bk}.{nm}"] = {"type": kind, "initial": False if kind == "boolean" else ""}
            cid = f"buy-{cat_idx}"
            act = f"buy{cat_idx}"
            ev = f"buy_{cat_idx}"
            doc.actions[act] = {"operation": "session.menu", "arguments": {"command": "mpBuy", "item": cat_idx}}
            small, _large = ICONS[item]
            ic = group(f"{cid}-ic", {
                "position": keyword("relative"), "display": keyword("block"),
                "width": length(36), "height": length(24), "margin-right": length(10), "flex-shrink": number(0),
            }, hud_svg.icon_nodes(small, f"{cid}-ic-g", 0, 0, 22))
            nm_lbl = _bound_label(doc, f"{cid}-label", f"{bk}.label", face="marine", size=15, line=20, tint=list(theme.text), nowrap=True, margin_bottom=0)
            nm_lbl["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0)})
            own_chk = vector(f"{cid}-chk", {"position": keyword("relative"), "display": keyword("none"),
                                            "width": length(14), "height": length(14), "margin-left": length(6), "flex-shrink": number(0)}, [
                path("t", [(1, 7), (5, 11), (13, 2)], closed=False, stroke=stroke(solid(rgb(VALUE)), 2.0))])
            doc.bind(f"{cid}-chk.display", f"{cid}-chk", "display", _sel(_s(f"{bk}.owned"), "block", "none"))
            pr = _bound_label(doc, f"{cid}-price", f"{bk}.price", size=15, line=20, tint=rgb(VALUE), nowrap=True, margin_bottom=0, align="right")
            pr["properties"].update({"width": keyword("auto"), "flex-shrink": number(0), "margin-left": length(8)})
            doc.bind(f"{cid}-price.color", f"{cid}-price", "color", [_sel(_s(f"{bk}.dear"), rgb(ERROR)[c], rgb(VALUE)[c]) for c in range(4)])
            top_r = group(f"{cid}-top", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                         "align-items": keyword("center"), "width": length(100, "%"), "margin-bottom": length(3),
                                         "pointer-events": keyword("none")}, [ic, nm_lbl, own_chk, pr])
            det = _bound_label(doc, f"{cid}-det", f"{bk}.detail", size=12, line=16, tint=list(theme.text_dim), margin_bottom=0)
            rsn = _bound_label(doc, f"{cid}-rsn", f"{bk}.reason", size=12, line=16, tint=rgb(ERROR), margin_bottom=0)
            rsn["properties"]["display"] = keyword("none")
            locked = _and(_not(_s(f"{bk}.available")), _not(_s(f"{bk}.owned")))
            doc.bind(f"{cid}-rsn.display", f"{cid}-rsn", "display", _sel(_and(locked, _ne(_s(f"{bk}.reason"), "")), "block", "none"))
            card = touch_list_card(doc, cid, PLACEHOLDER, {"event": ev}, [top_r, det, rsn], theme=theme, min_h=62, margin_bottom=8)
            card["properties"]["transform"] = transform()
            doc.bind(f"{cid}.display", cid, "display", _sel(_s(f"{bk}.shown"), "block", "none"))
            doc.bind(f"{cid}.opacity", cid, "opacity", _sel(_s(f"{bk}.available"), 1, 0.56))
            shake = f"shake-{cid}"
            doc.timelines.add(shake, 260, [track(cid, "transform", [(0, transform()), (50, transform(tx=-6)), (110, transform(tx=6)), (260, transform())])])
            doc.events[ev] = [{"op": "if", "condition": _s(f"{bk}.available"), "then": [{"op": "action", "action": act}],
                               "else": [{"op": "playTimeline", "timeline": shake}]}]
            cards.append(card)
            first_focus = [{"op": "if", "condition": _s(f"{bk}.shown"), "then": [{"op": "focus", "control": cid}],
                            **({"else": first_focus} if first_focus else {})}]
        if ident == "mods":
            empty = touch_card("page-mods-empty", theme, [label("mods-e-t", MODS_EMPTY, {"position": keyword("relative"), "display": keyword("block"),
                                                                                          **typeface("lowpixel", 14, 20, list(theme.text_dim)),
                                                                                          "white-space": keyword("normal")})], display="none")
            doc.bind("page-mods-empty.display", "page-mods-empty", "display", _sel(_eq(_s("mp.buy.mods_count"), 0), "block", "none"))
            cards.append(empty)
        pg = group(f"page-{ident}", {"position": keyword("relative"), "display": keyword("block" if idx == 0 else "none"),
                                     "width": length(100, "%")}, cards)
        doc.bind(f"page-{ident}.display", f"page-{ident}", "display", _sel(_eq(_s("card.tab"), idx), "block", "none"))
        page_groups.append(pg)
        focus.append(first_focus or [{"op": "focus", "control": f"tab-{ident}"}])

    close_btn = button(sizes, tl, "buy_close", VERB_RESUME, {"action": "mpClose"},
                       width="auto", theme=theme, primary=True, font_size=13, line_height=18, pad_y=11, nowrap=True, margin_bottom=0)
    close_btn["properties"].update({"margin-left": length(8), "min-width": length(110)})
    b_title = _bound_label(doc, "header-title", "mp.buy.title", face="marine", size=17, line=22, tint=list(theme.text), nowrap=True, margin_bottom=0)
    b_cred = _bound_label(doc, "header-credits", "mp.buy.credits", size=15, line=20, tint=rgb(VALUE), nowrap=True, margin_bottom=0)
    h_txt = group("buy-htxt", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("column"),
                               "flex-grow": number(1), "min-width": length(0)}, [b_title, b_cred])
    h_rule = vector("buy-hrule", {**absolute(left=0, bottom=0, right=0, height=1.5)}, [
        path("r", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.75)), 1.5))])
    header = group("buy-header", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "align-items": keyword("center"), "width": length(100, "%"), "min-height": length(HEADER_DP),
        "padding-left": length(12), "padding-right": length(10), "padding-top": length(6), "padding-bottom": length(6),
        "box-sizing": keyword("border-box"), "flex-shrink": number(0), "background-color": colour(list(theme.header_bg)),
    }, [h_rule, h_txt, close_btn])
    tab_bar = group("buy-tabs", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "width": length(100, "%"), "box-sizing": keyword("border-box"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP), "padding-top": length(8), "padding-bottom": length(2),
        "flex-shrink": number(0), "background-color": colour([0.015, 0.02, 0.012, 0.90]),
    }, tab_chips)
    inner = group("buy-col", {"position": keyword("relative"), "display": keyword("block"), "width": length(600),
                              "max-width": length(100, "%"), "margin-left": keyword("auto"), "margin-right": keyword("auto")}, page_groups)
    scroll = group("buy-scroll", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "flex-grow": number(1), "min-height": length(0), "overflow": keyword("auto"), "box-sizing": keyword("border-box"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP), "padding-top": length(10), "padding-bottom": length(20),
    }, [inner])
    card = group("card", {**FULL, "display": keyword("flex"), "flex-direction": keyword("column"), "opacity": number(0)},
                 [header, tab_bar, scroll])
    chrome = group("chrome", {**FULL, "display": keyword("block")}, [card])
    doc.bind("chrome.display", "chrome", "display", _sel(_s("card.released"), "none", "block"))
    _mp_overlay_motion(doc, BUY_TABS, focus)
    return _finish(doc, group("screen", {
        **FULL, "font-family": font(theme.face), "font-size": length(16), "color": colour(list(theme.text)),
    }, [*backdrop(doc), chrome]))


# --------------------------------------------------------- 5. MP Summary

def touch_mp_summary() -> dict:
    """Dedicated 1:1 physical-dp End-of-Match Summary overlay: result banner,
    Summary / Statistics / Scoreboard tabs, standings, chat feed + touch chat
    trigger, and sticky NEXT GAME / READY footer."""
    from retained_mp_menus import BAND_TINTS, backdrop
    from retained_mp_summary import (
        CHAT_HEADING, CHAT_HINT, CHAT_LIMIT, CHAT_SLOTS, NEXT_GAME, READY_WORD,
        SUMMARY_ROWS, SUMMARY_TABS,
    )
    theme = MARINE_THEME
    doc = Document("openq4.mp_summary")
    doc.state.update({
        "card.tab": {"type": "number", "initial": 0},
        "card.leaving": {"type": "number", "initial": -1},
        "card.released": {"type": "boolean", "initial": False},
        "reduced_motion": {"type": "boolean", "initial": False, "cvar": "ui_retainedReducedMotion"},
        "mp.title": {"type": "string", "initial": ""},
        "mp.mode": {"type": "string", "initial": ""},
        "mp.clock": {"type": "string", "initial": ""},
        "mp.score": {"type": "string", "initial": ""},
        "mp.summary.result": {"type": "string", "initial": ""},
        "mp.summary.result_color": {"type": "number", "initial": 3},
        "mp.summary.result_detail": {"type": "string", "initial": ""},
        "mp.summary.result_score": {"type": "string", "initial": ""},
        "mp.summary.teams": {"type": "boolean", "initial": False},
        "mp.summary.advance_sent": {"type": "boolean", "initial": False},
        "mp.summary.typing": {"type": "boolean", "initial": False},
        "mp.summary.entry_before": {"type": "string", "initial": ""},
        "mp.summary.entry_after": {"type": "string", "initial": ""},
        "mp.summary.entry_left": {"type": "number", "initial": CHAT_LIMIT},
        "mp.summary.entry_team": {"type": "boolean", "initial": False},
        "mp.summary.my_team": {"type": "number", "initial": 0},
        "mp.summary.channels": {"type": "boolean", "initial": False},
        "mp.players.kills_shown": {"type": "boolean", "initial": False},
    })
    doc.session("mpClose", "mpClose")
    doc.session("mpSummaryChat", "mpSummaryChat")
    doc.events["summary_chat"] = [{"op": "action", "action": "mpSummaryChat"}]
    doc.events["chatType"] = []

    sizes = Sizes(None)
    tl = doc.timelines.items

    # Result banner
    r_title = _bound_label(doc, "summary-result-title", "mp.summary.result", face="marine", size=19, line=24, tint=[1, 1, 1, 0.96], margin_bottom=2)
    r_sub = group("summary-r-sub", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
                                    "justify-content": keyword("space-between"), "width": length(100, "%")}, [
        _bound_label(doc, "summary-result-detail", "mp.summary.result_detail", size=13, line=18, tint=list(theme.text_dim), nowrap=True, margin_bottom=0),
        _bound_label(doc, "summary-result-score", "mp.summary.result_score", size=18, line=20, tint=rgb(VALUE), nowrap=True, margin_bottom=0, align="right"),
    ])
    r_sub["children"][0]["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0)})
    r_sub["children"][1]["properties"].update({"width": keyword("auto"), "flex-shrink": number(0), "margin-left": length(8)})
    res_card = touch_card("summary-result-card", theme, [r_title, r_sub], margin_bottom=10)

    # --- Tab 0: SUMMARY (Standings + Chat) ---
    stand_nodes = [res_card]
    for p, row_cnt in enumerate(SUMMARY_ROWS):
        key = f"mp.summary.p{p}"
        doc.state.update({
            f"{key}.shown": {"type": "boolean", "initial": False}, f"{key}.band": {"type": "boolean", "initial": False},
            f"{key}.title": {"type": "string", "initial": ""}, f"{key}.color": {"type": "number", "initial": 3},
            f"{key}.score": {"type": "string", "initial": ""}, f"{key}.count": {"type": "number", "initial": 0},
        })
        bt = _bound_label(doc, f"summary-p{p}-title", f"{key}.title", face="marine", size=14, line=24, tint=[1, 1, 1, 0.96], nowrap=True, margin_bottom=0)
        bs = _bound_label(doc, f"summary-p{p}-score", f"{key}.score", size=15, line=24, tint=rgb(VALUE), nowrap=True, margin_bottom=0, align="right")
        bt["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0)})
        bs["properties"].update({"width": keyword("auto"), "flex-shrink": number(0)})
        band = group(f"summary-p{p}-band", {
            "position": keyword("relative"), "display": keyword("none"), "flex-direction": keyword("row"),
            "align-items": keyword("center"), "width": length(100, "%"), "height": length(28),
            "padding-left": length(10), "padding-right": length(10), "box-sizing": keyword("border-box"),
            "background-color": colour(rgb(BAND_TINTS[3], 0.45)), "margin-bottom": length(4),
        }, [bt, bs])
        doc.bind(f"summary-p{p}-band.display", f"summary-p{p}-band", "display", _sel(_and(_s(f"{key}.shown"), _s(f"{key}.band")), "flex", "none"))
        stand_nodes.append(band)
        for r in range(row_cnt):
            rk = f"mp.summary.p{p}r{r}"
            doc.state.update({
                f"{rk}.name": {"type": "string", "initial": ""}, f"{rk}.clan": {"type": "string", "initial": ""},
                f"{rk}.score": {"type": "string", "initial": ""}, f"{rk}.place": {"type": "string", "initial": ""},
                f"{rk}.you": {"type": "boolean", "initial": False}, f"{rk}.tint": {"type": "number", "initial": 0},
                **{f"{rk}.w{k}": {"type": "number", "initial": -1} for k in range(3)},
            })
            rid = f"summary-p{p}r{r}"
            pl = _bound_label(doc, f"{rid}-place", f"{rk}.place", size=13, line=20, tint=list(theme.text_dim), nowrap=True, margin_bottom=0)
            pl["properties"].update({"width": length(26), "flex-shrink": number(0)})
            nm = _bound_label(doc, f"{rid}-name", f"{rk}.name", size=14, line=20, tint=list(theme.text), nowrap=True, margin_bottom=0)
            nm["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0)})
            sc = _bound_label(doc, f"{rid}-score", f"{rk}.score", size=14, line=20, tint=rgb(VALUE), nowrap=True, margin_bottom=0, align="right")
            sc["properties"].update({"width": length(46), "flex-shrink": number(0), "margin-left": length(6)})
            row_n = group(rid, {
                "position": keyword("relative"), "display": keyword("none"), "flex-direction": keyword("row"),
                "align-items": keyword("center"), "width": length(100, "%"), "min-height": length(32),
                "padding-left": length(10), "padding-right": length(10), "padding-top": length(5), "padding-bottom": length(5),
                "box-sizing": keyword("border-box"), "margin-bottom": length(3), "background-color": colour([1, 1, 1, 0.08]),
            }, [pl, nm, sc])
            doc.bind(f"{rid}.display", rid, "display", _sel({"op": "<", "args": [r, _s(f"{key}.count")]}, "flex", "none"))
            doc.bind(f"{rid}.background-color", rid, "background-color", [1, 1, 1, _sel(_s(f"{rk}.you"), 0.25, 0.08)])
            stand_nodes.append(row_n)

    # Chat history + touch chat input trigger
    chat_nodes = [heading(sizes, "sum-chat-h", CHAT_HEADING, theme=theme, size=14)]
    for idx in range(CHAT_SLOTS):
        ck = f"mp.summary.chat{idx}"
        doc.state.update({f"{ck}.live": {"type": "boolean", "initial": False}, f"{ck}.name": {"type": "string", "initial": ""},
                          f"{ck}.text": {"type": "string", "initial": ""}, f"{ck}.kind": {"type": "number", "initial": 0},
                          f"{ck}.team": {"type": "number", "initial": -1}, f"{ck}.you": {"type": "boolean", "initial": False}})
        line = group(f"sum-chat-{idx}", {"position": keyword("relative"), "display": keyword("none"), "flex-direction": keyword("row"),
                                         "flex-wrap": keyword("wrap"), "width": length(100, "%"), "margin-bottom": length(4)}, [
            _bound_label(doc, f"sum-chat-{idx}-n", f"{ck}.name", size=13, line=17, tint=[1, 1, 1, 0.95], margin_bottom=0),
            _bound_label(doc, f"sum-chat-{idx}-t", f"{ck}.text", size=13, line=17, tint=rgb("#FFFF8D"), margin_bottom=0),
        ])
        line["children"][0]["properties"].update({"width": keyword("auto"), "margin-right": length(6)})
        line["children"][1]["properties"].update({"width": keyword("auto"), "flex-grow": number(1), "min-width": length(0)})
        doc.bind(f"sum-chat-{idx}.display", f"sum-chat-{idx}", "display", _sel(_s(f"{ck}.live"), "flex", "none"))
        chat_nodes.append(line)
    chat_btn = button(sizes, tl, "summary-chat-field", CHAT_HINT, {"event": "summary_chat"}, theme=theme, font_size=14, pad_y=12, margin_bottom=0)
    chat_nodes.append(chat_btn)
    chat_card = touch_card("summary-chat-card", theme, chat_nodes, margin_bottom=0)
    page_summary = [*stand_nodes, chat_card]

    # --- Tab 1: STATISTICS ---
    st_roster, st_focus = _touch_player_roster(doc, "statistics", interactive=True)
    st_stats = _touch_player_stats_card(doc, plates=False, match_awards=True)
    page_stats = [st_stats, *st_roster]

    # --- Tab 2: SCOREBOARD ---
    sb_roster, _ = _touch_player_roster(doc, "board", interactive=False)
    page_board = sb_roster

    tab_chips, page_groups = [], []
    for idx, (ident, key, _win) in enumerate(SUMMARY_TABS):
        tab_chips.append(touch_chip(doc, f"tab-{ident}", key, {"event": f"tab_{ident}"}, theme=theme, active=_eq(_s("card.tab"), idx)))
    for idx, (ident, children) in enumerate((("summary", page_summary), ("statistics", page_stats), ("scoreboard", page_board))):
        pg = group(f"page-{ident}", {"position": keyword("relative"), "display": keyword("block" if idx == 0 else "none"),
                                     "width": length(100, "%")}, children)
        doc.bind(f"page-{ident}.display", f"page-{ident}", "display", _sel(_eq(_s("card.tab"), idx), "block", "none"))
        page_groups.append(pg)

    # Header + tab bar + Next Game footer
    s_title = _bound_label(doc, "header-title", "mp.title", face="marine", size=17, line=22, tint=list(theme.text), nowrap=True, margin_bottom=0)
    s_meta = _bound_label(doc, "header-mode", "mp.mode", size=12, line=16, tint=list(theme.text_dim), nowrap=True, margin_bottom=0)
    h_txt = group("sum-htxt", {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("column"),
                               "flex-grow": number(1), "min-width": length(0)}, [s_title, s_meta])
    h_clk = _bound_label(doc, "header-clock", "mp.clock", size=15, line=22, tint=rgb(VALUE), nowrap=True, margin_bottom=0, align="right")
    h_clk["properties"].update({"width": keyword("auto"), "flex-shrink": number(0), "margin-left": length(8)})
    h_rule = vector("sum-hrule", {**absolute(left=0, bottom=0, right=0, height=1.5)}, [
        path("r", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.75)), 1.5))])
    header = group("sum-header", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "align-items": keyword("center"), "width": length(100, "%"), "min-height": length(HEADER_DP),
        "padding-left": length(12), "padding-right": length(12), "padding-top": length(6), "padding-bottom": length(6),
        "box-sizing": keyword("border-box"), "flex-shrink": number(0), "background-color": colour(list(theme.header_bg)),
    }, [h_rule, h_txt, h_clk])
    tab_bar = group("sum-tabs", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("row"),
        "flex-wrap": keyword("wrap"), "width": length(100, "%"), "box-sizing": keyword("border-box"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP), "padding-top": length(8), "padding-bottom": length(2),
        "flex-shrink": number(0), "background-color": colour([0.015, 0.02, 0.012, 0.90]),
    }, tab_chips)

    next_btn = button(sizes, tl, "summary_next", NEXT_GAME, {"action": "mpClose"}, theme=theme, primary=True, margin_bottom=0)
    doc.bind("summary_next-label.text", "summary_next-label", "text", _sel(_s("mp.summary.advance_sent"), READY_WORD, NEXT_GAME))
    doc.bind("summary_next.enabled", "summary_next", "enabled", _not(_s("mp.summary.advance_sent")))
    f_rule = vector("sum-frule", {**absolute(left=0, top=0, right=0, height=1.5)}, [
        path("r", [(0, 0.75), ({"fraction": 1}, 0.75)], closed=False, stroke=stroke(solid(rgb(theme.rail_card, 0.75)), 1.5))])
    footer = group("sum-footer", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP), "padding-top": length(8), "padding-bottom": length(8),
        "box-sizing": keyword("border-box"), "flex-shrink": number(0), "background-color": colour(list(theme.header_bg)),
    }, [f_rule, next_btn])

    inner = group("sum-col", {"position": keyword("relative"), "display": keyword("block"), "width": length(640),
                              "max-width": length(100, "%"), "margin-left": keyword("auto"), "margin-right": keyword("auto")}, page_groups)
    scroll = group("sum-scroll", {
        "position": keyword("relative"), "display": keyword("block"), "width": length(100, "%"),
        "flex-grow": number(1), "min-height": length(0), "overflow": keyword("auto"), "box-sizing": keyword("border-box"),
        "padding-left": length(MARGIN_DP), "padding-right": length(MARGIN_DP), "padding-top": length(10), "padding-bottom": length(20),
    }, [inner])
    card = group("card", {**FULL, "display": keyword("flex"), "flex-direction": keyword("column"), "opacity": number(0)},
                 [header, tab_bar, scroll, footer])
    chrome = group("chrome", {**FULL, "display": keyword("block")}, [card])
    doc.bind("chrome.display", "chrome", "display", _sel(_s("card.released"), "none", "block"))

    focus = [
        [{"op": "focus", "control": "summary_next"}],
        [{"op": "focus", "control": "tab-statistics"}, *st_focus],
        [{"op": "focus", "control": "tab-scoreboard"}],
    ]
    _mp_overlay_motion(doc, SUMMARY_TABS, focus)
    return _finish(doc, group("screen", {
        **FULL, "font-family": font(theme.face), "font-size": length(16), "color": colour(list(theme.text)),
    }, [*backdrop(doc), chrome]))
