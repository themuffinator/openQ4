"""The retained Multiplayer Preferences sub-page (guis/menu/mp_preferences.rui):
all multiplayer-specific client preferences gathered in one tabbed sub-page
under MULTIPLAYER (and reachable directly from the in-match Escape card's
Settings page), keeping Settings -> Game Options free of multiplayer-only
options and Player Setup focused on character identity.

Four tabs of at most two columns in the settings sub-page frame
(retained_settings_rows):
- GAMEPLAY: Combat & Match (Weapon Order, Auto Join, Death Camera, Player Lean,
  Predict Weapon Switch, Precache Player Models), Match Recording
  (ui_autoAction), Online & Network (Player Identity, Server Downloads, Max
  Network Rate, Lagometer), and Spectating (Follow View, Spectator Speed,
  Chase Camera Distance & Height).
- AUDIO: Multiplayer Audio (Announcer, Announcer Volume, Ambient Volume, Hit
  Sound) and Voice Chat (Microphone access, Send Voice, Receive Voice, Receive
  Volume, Mic Input Volume, Voice Echo).
- HUD: Match HUD (Objective Markers, Crosshair Names, Crosshair Ammo, Item
  Timers, Team Locations, Local Clock, Speedometer, Movement Keys), Horde Radar
  (position, scale, range), Combat Feedback (Damage Numbers, style, scale,
  Score Plums) and Chat (display time, history lines, opacity, text scale).
- APPEARANCE: Opponents (Force Model, Force Marine Model, Force Strogg Model,
  Outline, Rim Light, Effect Color, Brightskin, Bright Color, Outline Width,
  Opponent Weapon Style), Teammates (Outline, Rim Light, Effect Color,
  Brightskin, Bright Color) and Items & Shadows (Pickup Style, Player Shadows,
  Item Shadows)."""
from __future__ import annotations

from build_retained_screens import U, Document, absolute, colour, group, keyword, path, solid, stroke, vector
from retained_mp_menus import APPEARANCE_ROWS, OUTLINE_WIDTHS
from retained_player_setup import WEAPON_ORDER_LABEL, check_weapon_order_fits, weapon_order_modal
import retained_settings_rows as rsr
from retained_settings_rows import (button_row, choice, cvar_row, cvar_settings, heading, inverted_toggle, requires,
                                    rows_value_column, setting_row, settings_subpage, slider, toggle)

PREFIX = "mpprefs"
CRUMB = "#str_200002"                      # MULTIPLAYER
TITLE = "#str_234000"                      # PREFERENCES
MODELS = 64                                # RETAINED_MP_PREFS_MODELS in the session

# Session-computed value verbs, in the order HandleRetainedMpPreferencesRequest
# handles them (RETAINED_MP_PREFS_VERBS in src/framework/Session_menu.cpp).
VERBS = (
    "mpPrefsAnnouncerVolume", "mpPrefsAmbientVolume", "mpPrefsVoiceVolume",
    "mpPrefsAutoDemo", "mpPrefsAutoScreenshot", "mpPrefsAutoStats",
    "mpPrefsForceModel", "mpPrefsForceMarine", "mpPrefsForceStrogg",
)

NETWORK_RATES = (16000, 25600, 64000, 128000, 256000)


def verb_slider(ident: str, label: str, verb: str, state: str, minimum: int, maximum: int, step: int) -> tuple:
    return ("verb_slider", ident, label, verb, (state, minimum, maximum, step))


def verb_toggle(ident: str, label: str, verb: str, state: str) -> tuple:
    return ("verb_toggle", ident, label, verb, state)


def force_model(ident: str, label: str, verb: str, state: str) -> tuple:
    return ("force_model", ident, label, verb, state)


SECTIONS = (
    ("combat", "#str_234005", (
        ("weapon_order", "mpprefs_weaponorder", WEAPON_ORDER_LABEL, "weaponOrderShow", None),
        toggle("mpprefs_autojoin", "#str_234015", "ui_autoJoin"),
        toggle("mpprefs_deathcamera", "#str_234016", "g_deathCamera"),
        slider("mpprefs_playerlean", "#str_234017", "g_playerLean", 0, 1, 0.1, 1),
        toggle("mpprefs_predictswitch", "#str_234018", "net_clientPredictWeaponSwitch"),
        toggle("mpprefs_precachemodels", "#str_234019", "g_precachePlayerModels"),
    )),
    ("recording", "#str_234006", (
        verb_toggle("mpprefs_autodemo", "#str_234020", "mpPrefsAutoDemo", "mpprefs.autoDemo"),
        verb_toggle("mpprefs_autoss", "#str_234021", "mpPrefsAutoScreenshot", "mpprefs.autoScreenshot"),
        verb_toggle("mpprefs_autostats", "#str_234022", "mpPrefsAutoStats", "mpprefs.autoStats"),
    )),
    ("network", "#str_234007", (
        toggle("mpprefs_identity", "#str_232837", "ui_identity"),
        choice("mpprefs_downloads", "#str_234023", "net_clientDownload", "#str_234024", (0, 1, 2)),
        choice("mpprefs_maxrate", "#str_234025", "net_clientMaxRate", "#str_234026", NETWORK_RATES),
        toggle("mpprefs_lagometer", "#str_234027", "net_clientLagOMeter"),
    )),
    ("spectating", "#str_232621", (
        choice("mpprefs_followview", "#str_232618", "g_spectatorFollowView", "#str_232619", (0, 1, 2)),
        slider("mpprefs_spectatorspeed", "#str_232617", "ui_spectatorSpeed", 25, 300, 5),
        slider("mpprefs_chaserange", "#str_234028", "g_chaseCameraRange", 32, 256, 8),
        slider("mpprefs_chaseheight", "#str_234029", "g_chaseCameraHeight", -16, 96, 4),
    )),
    ("mpaudio", "#str_234008", (
        choice("mpprefs_announcer", "#str_233740", "g_announcer", "#str_233741", (0, 1)),
        verb_slider("mpprefs_announcervolume", "#str_234030", "mpPrefsAnnouncerVolume", "mpprefs.announcerVolume", 0, 100, 5),
        verb_slider("mpprefs_ambientvolume", "#str_234031", "mpPrefsAmbientVolume", "mpprefs.ambientVolume", 0, 100, 5),
        choice("mpprefs_hitsound", "#str_232609", "hud_hitSound", "#str_232610", (0, 1, 2, 3)),
    )),
    ("voice", "#str_231006", (
        toggle("mpprefs_voicecapture", "#str_231301", "s_voiceChatCapture"),
        toggle("mpprefs_voicesend", "#str_201017", "s_voiceChatSend"),
        toggle("mpprefs_voicereceive", "#str_201018", "s_voiceChatReceive"),
        verb_slider("mpprefs_voicevolume", "#str_201019", "mpPrefsVoiceVolume", "mpprefs.voiceVolume", 0, 100, 5),
        slider("mpprefs_voicemic", "#str_201030", "s_micInputLevel", 0, 10, 0.5, 1),
        toggle("mpprefs_voiceecho", "#str_201020", "s_voiceChatEcho"),
    )),
    ("matchhud", "#str_234009", (
        toggle("mpprefs_objectivemarkers", "#str_234032", "hud_objectiveMarkers"),
        choice("mpprefs_crosshairnames", "#str_232611", "hud_crosshairNames", "#str_232612", (0, 1, 2)),
        toggle("mpprefs_crosshairammo", "#str_232613", "hud_crosshairAmmo"),
        toggle("mpprefs_itemtimers", "#str_232603", "hud_itemTimers"),
        toggle("mpprefs_teamlocations", "#str_232614", "hud_teamLocations"),
        choice("mpprefs_localclock", "#str_232615", "hud_localClock", "#str_232616", (0, 1, 2)),
        toggle("mpprefs_showspeed", "#str_234033", "hud_showSpeed"),
        toggle("mpprefs_showinput", "#str_234034", "hud_showInput"),
    )),
    ("radar", "#str_234010", (
        choice("mpprefs_horderadar", "#str_234035", "hud_hordeRadar", "#str_234036", (0, 1, 2, 3)),
        slider("mpprefs_radarscale", "#str_234037", "hud_hordeRadarScale", 0.7, 1.6, 0.1, 1),
        slider("mpprefs_radarrange", "#str_234038", "hud_hordeRadarRange", 600, 3000, 100),
    )),
    ("feedback", "#str_234011", (
        choice("mpprefs_damagenumbers", "#str_234039", "hud_damageNumbers", "#str_234040", (0, 1, 2)),
        choice("mpprefs_damagenumberstyle", "#str_234041", "hud_damageNumberStyle", "#str_234042", (1, 2, 3)),
        slider("mpprefs_damagenumberscale", "#str_234043", "hud_damageNumberScale", 0.25, 4, 0.25, 2),
        toggle("mpprefs_scoreplums", "#str_233998", "hud_scorePlums"),
    )),
    ("chat", "#str_234012", (
        slider("mpprefs_chattime", "#str_234044", "ui_chatTime", 0, 60, 1),
        slider("mpprefs_chatlines", "#str_234045", "ui_chatLines", 2, 16, 1),
        slider("mpprefs_chatalpha", "#str_234046", "ui_chatAlpha", 0, 1, 0.1, 1),
        slider("mpprefs_chatscale", "#str_234047", "ui_chatScale", 0.75, 2, 0.05, 2),
    )),
    ("opponents", "#str_42037", (
        force_model("mpprefs_forcemodel", "#str_41204", "mpPrefsForceModel", "mpprefs.forceModel"),
        force_model("mpprefs_forcemarine", "#str_234048", "mpPrefsForceMarine", "mpprefs.forceMarine"),
        force_model("mpprefs_forcestrogg", "#str_234049", "mpPrefsForceStrogg", "mpprefs.forceStrogg"),
        choice("mpprefs_enemy_outline", APPEARANCE_ROWS[0][0], APPEARANCE_ROWS[0][1], APPEARANCE_ROWS[0][3], APPEARANCE_ROWS[0][4]),
        choice("mpprefs_enemy_rimlight", APPEARANCE_ROWS[1][0], APPEARANCE_ROWS[1][1], APPEARANCE_ROWS[1][3], APPEARANCE_ROWS[1][4]),
        choice("mpprefs_enemy_color", APPEARANCE_ROWS[2][0], APPEARANCE_ROWS[2][1], APPEARANCE_ROWS[2][3], APPEARANCE_ROWS[2][4]),
        choice("mpprefs_enemy_brightskin", APPEARANCE_ROWS[3][0], APPEARANCE_ROWS[3][1], APPEARANCE_ROWS[3][3], APPEARANCE_ROWS[3][4]),
        choice("mpprefs_enemy_brightskin_color", APPEARANCE_ROWS[4][0], APPEARANCE_ROWS[4][1], APPEARANCE_ROWS[4][3], APPEARANCE_ROWS[4][4]),
        choice("mpprefs_outline_width", "#str_41211", "cl_player_outline_width", "#str_41214", OUTLINE_WIDTHS),
        choice("mpprefs_opponentweapons", "#str_41217", "g_mpFlatOpponentWeapons", "#str_41218", (0, 1)),
    )),
    ("teammates", "#str_42038", (
        choice("mpprefs_team_outline", APPEARANCE_ROWS[0][0], APPEARANCE_ROWS[0][2], APPEARANCE_ROWS[0][3], APPEARANCE_ROWS[0][4]),
        choice("mpprefs_team_rimlight", APPEARANCE_ROWS[1][0], APPEARANCE_ROWS[1][2], APPEARANCE_ROWS[1][3], APPEARANCE_ROWS[1][4]),
        choice("mpprefs_team_color", APPEARANCE_ROWS[2][0], APPEARANCE_ROWS[2][2], APPEARANCE_ROWS[2][3], APPEARANCE_ROWS[2][4]),
        choice("mpprefs_team_brightskin", APPEARANCE_ROWS[3][0], APPEARANCE_ROWS[3][2], APPEARANCE_ROWS[3][3], APPEARANCE_ROWS[3][4]),
        choice("mpprefs_team_brightskin_color", APPEARANCE_ROWS[4][0], APPEARANCE_ROWS[4][2], APPEARANCE_ROWS[4][3], APPEARANCE_ROWS[4][4]),
    )),
    ("items", "#str_234013", (
        choice("mpprefs_simpleitems", "#str_41215", "g_simpleItems", "#str_41216", (0, 1, 2, 3)),
        inverted_toggle("mpprefs_playershadows", "#str_234050", "g_skipPlayerShadowsMP"),
        inverted_toggle("mpprefs_itemshadows", "#str_234051", "g_skipItemShadowsMP"),
    )),
)

TABS = (
    ("gameplay", "#str_231544", (("combat", "recording"), ("network", "spectating"))),
    ("audio", "#str_229901", (("mpaudio",), ("voice",))),
    ("hud", "#str_231235", (("matchhud", "radar"), ("feedback", "chat"))),
    ("appearance", "#str_232620", (("opponents",), ("teammates", "items"))),
)

COLOR_ROWS = (
    ("mpprefs_enemy_color", "cl_player_visibility_enemy_color", APPEARANCE_ROWS[2][4]),
    ("mpprefs_enemy_brightskin_color", "cl_player_brightskin_enemy_color", APPEARANCE_ROWS[4][4]),
    ("mpprefs_team_color", "cl_player_visibility_team_color", APPEARANCE_ROWS[2][4]),
    ("mpprefs_team_brightskin_color", "cl_player_brightskin_team_color", APPEARANCE_ROWS[4][4]),
)


def setting_rows() -> list:
    """Every row that sets a CVar directly through settings.player.set."""
    return cvar_settings(row for _section, _heading, rows in SECTIONS for row in rows)


def _cvar(name: str) -> dict:
    return {"state": f"cvar.{name}"}


def dependencies() -> dict:
    chase_active = {"op": "||", "args": [{"op": "!=", "args": [_cvar("g_spectatorFollowView"), 0]}, _cvar("g_deathCamera")]}
    damage_on = {"op": "!=", "args": [_cvar("hud_damageNumbers"), 0]}
    radar_on = {"op": "!=", "args": [_cvar("hud_hordeRadar"), 0]}
    enemy_effect = {"op": "||", "args": [{"op": "!=", "args": [_cvar("cl_player_outline_enemy"), "0"]},
                                         {"op": "!=", "args": [_cvar("cl_player_rimlight_enemy"), "0"]}]}
    team_effect = {"op": "||", "args": [{"op": "!=", "args": [_cvar("cl_player_outline_team"), "0"]},
                                        {"op": "!=", "args": [_cvar("cl_player_rimlight_team"), "0"]}]}
    any_outline = {"op": "||", "args": [{"op": "!=", "args": [_cvar("cl_player_outline_enemy"), "0"]},
                                        {"op": "!=", "args": [_cvar("cl_player_outline_team"), "0"]}]}
    capture = _cvar("s_voiceChatCapture")
    return {
        "mpprefs_chaserange": chase_active,
        "mpprefs_chaseheight": chase_active,
        "mpprefs_voicesend": capture,
        "mpprefs_voicevolume": _cvar("s_voiceChatReceive"),
        "mpprefs_voicemic": capture,
        "mpprefs_voiceecho": capture,
        "mpprefs_radarscale": radar_on,
        "mpprefs_radarrange": radar_on,
        "mpprefs_damagenumberstyle": damage_on,
        "mpprefs_damagenumberscale": damage_on,
        "mpprefs_enemy_color": enemy_effect,
        "mpprefs_enemy_brightskin_color": {"op": "!=", "args": [_cvar("cl_player_brightskin_enemy"), "0"]},
        "mpprefs_team_color": team_effect,
        "mpprefs_team_brightskin_color": {"op": "!=", "args": [_cvar("cl_player_brightskin_team"), "0"]},
        "mpprefs_outline_width": any_outline,
    }


def _color_chip(doc: Document, row: str, value: dict, colours: tuple) -> list:
    """A 14 dp colour swatch sitting before a choice row's chevron."""
    channels = [[float(part) for part in text.split()] for text in colours]

    def channel(index: int):
        result = channels[-1][index]
        for text, parts in reversed(list(zip(colours[:-1], channels[:-1]))):
            result = {"op": "select", "args": [{"op": "==", "args": [value, text]}, parts[index], result]}
        return result

    width = U * rsr.COLUMN_W
    row_h = U * rsr.ROW_PITCH
    box = absolute(left=round(width - 64, 3), top=round((row_h - 14) / 2, 3), width=14, height=14)
    chip = group(f"{row}-chip", {**box, "background-color": colour([*channels[0], 1]), "pointer-events": keyword("none")})
    doc.bind(f"{row}-chip.background-color", f"{row}-chip", "background-color", [channel(0), channel(1), channel(2), 1])
    edge = vector(f"{row}-chip-edge", {**box, "pointer-events": keyword("none")}, [
        path("edge", [(0.5, 0.5), (13.5, 0.5), (13.5, 13.5), (0.5, 13.5)], stroke=stroke(solid([1, 1, 1, 0.45]), 1))])
    return [chip, edge]


def _prefs_row(doc: Document, row: tuple, value_x: float) -> dict:
    kind, ident, label, binding, extra = row
    if kind == "weapon_order":
        doc.session("weaponOrderOpen", "weaponOrderOpen")
        doc.events["weaponOrderShow"] = [{"op": "action", "action": "weaponOrderOpen"}, {"op": "call", "event": "weaponOrderModalShow"}]
        return button_row(doc, ident, label, value_x, None, {"event": binding})
    if kind == "verb_slider":
        state, minimum, maximum, step = extra
        return setting_row(doc, ident, label, "slider", value_x, value={"state": state}, action=binding,
                           slider=(minimum, maximum, step, 0))
    if kind == "verb_toggle":
        return setting_row(doc, ident, label, "toggle", value_x, value={"state": extra}, action=binding)
    if kind == "force_model":
        entries = [(("#str_41207", 0), -1)] + [({"state": f"{extra}.{idx}.label"}, idx) for idx in range(MODELS)]
        count = {"op": "+", "args": [{"state": f"{extra}.count"}, 1]}
        return setting_row(doc, ident, label, "choice", value_x, value={"state": extra}, action=binding,
                           entries=entries, count=count)
    return cvar_row(doc, row, value_x)


def mp_preferences_document(touch: bool = False) -> dict:
    check_weapon_order_fits()
    doc = Document("openq4.mp_preferences")
    doc.state.update({
        "mpprefs.announcerVolume": {"type": "number", "initial": 100},
        "mpprefs.ambientVolume": {"type": "number", "initial": 100},
        "mpprefs.voiceVolume": {"type": "number", "initial": 100},
        "mpprefs.autoDemo": {"type": "boolean", "initial": False},
        "mpprefs.autoScreenshot": {"type": "boolean", "initial": False},
        "mpprefs.autoStats": {"type": "boolean", "initial": False},
    })
    for prefix in ("mpprefs.forceModel", "mpprefs.forceMarine", "mpprefs.forceStrogg"):
        doc.state[prefix] = {"type": "number", "initial": -1}
        doc.state[f"{prefix}.count"] = {"type": "number", "initial": 0}
        for idx in range(MODELS):
            doc.state[f"{prefix}.{idx}.label"] = {"type": "string", "initial": ""}
    for _section, _heading, rows in SECTIONS:
        for kind, _ident, _label, binding, _extra in rows:
            if kind in ("verb_slider", "verb_toggle", "force_model"):
                doc.actions[binding] = {
                    "operation": "session.menuValue",
                    "input": "boolean" if kind == "verb_toggle" else "number",
                    "arguments": {"command": binding, "value": {"input": "value"}},
                }

    sections = {section: (heading_key, rows) for section, heading_key, rows in SECTIONS}
    # Compute each tab's value column from its own rows so narrow tabs keep generous value room.
    built = {}
    for _tab_id, _tab_key, columns in TABS:
        tab_rows = [row for col in columns for sec in col for row in sections[sec][1]]
        value_x = rows_value_column(tab_rows)
        for row in tab_rows:
            built[row[1]] = _prefs_row(doc, row, value_x)

    for ident, cvar, colours in COLOR_ROWS:
        built[ident]["children"] += _color_chip(doc, ident, {"state": f"cvar.{cvar}"}, colours)

    for ident, condition in dependencies().items():
        requires(doc, built[ident], condition)

    tabs = []
    for ident, key, columns in TABS:
        laid = []
        for col in columns:
            items = []
            for sec in col:
                heading_key, rows = sections[sec]
                items += [heading(heading_key), *(built[row[1]] for row in rows)]
            laid.append(items)
        tabs.append((ident, key, laid))

    if sorted(node["id"] for node in built.values()) != sorted(
        node["id"] for _ident, _key, laid in tabs for column in laid for node in column if isinstance(node, dict)
    ):
        raise SystemExit("the Multiplayer Preferences tabs must hold every row once")

    from retained_touch import touch_subpage
    frame = touch_subpage if touch else settings_subpage
    return frame(doc, PREFIX, TITLE, tabs, crumb=CRUMB, back_command="mpPrefsBack", overlays=[weapon_order_modal(doc)])
