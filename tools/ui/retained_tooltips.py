"""Menu tooltips (docs/dev/ui/tooltips.md; docs/dev/ui-visual-design.md
sections 7 and 8, WID-012; UI-01): a short explanation of a setting that waits until the player rests
on it, and stays out of the way otherwise.

A settings page's rows each name a tooltip (Control::tooltip), a sentence
or two in the language tables saying what the setting does and what it
costs. The page carries one tooltip card (Document.h's TooltipSpec): the
section 7 small popover, a compact cut plate whose black body sits inside
one marine.rail.card rail with an 8 dp cut at its top-trailing and
bottom-leading corners, a second rail inside the top cut, and the text in
a 13 dp face, a step under the settings rows' 14, wrapping at 280 dp.

The runtime decides when it shows: 300 ms after the pointer comes to rest
on a row, at once when the pointer moves on from one row's tooltip to the
next, 500 ms after keyboard or controller focus lands on a row, never under
a finger, never while a list is open or a field is being typed in, and
never again on the same row after a press, key, wheel or edit until the
subject changes. It places the card clear of the pointer's arrow, or under
the focused row, inside the safe area; the card takes no input. The card
fades in over the section 8 `tooltip` token (100 ms) and drifts 4 dp into
place, and fades out over `popover.leave` (80 ms) unless another replaces
it; reduced motion shows it at once and keeps the fade within 80 ms. `ui_tooltips 0` (Game Options,
Accessibility, Menu Tooltips) turns them off.

Every value row of the pages this module serves must name a tooltip:
generation fails on a row without one, or on a table entry for a row the
page does not have."""
from __future__ import annotations

import build_retained_screens as b
from build_retained_screens import (EASE_OUT, RAIL_CARD, absolute, group, keyword, label, length, number, path, rgb, solid,
                                    stroke, track, transform, typeface, vector)
from retained_mp_menus import PLACEHOLDER

STATE = "tooltip.text"                     # the runtime's: the shown tooltip's text, empty while none shows
ENABLED = "tooltip.enabled"                # ui_tooltips
CARD = "tooltip"
ENTER = "tooltip.enter"
ENTER_MS = 100                             # section 8's tooltip token
LEAVE = "tooltip.leave"
LEAVE_MS = 80                              # section 8's popover.leave: linear opacity
DRIFT = 4.0                                # dp the card travels into place
MAX_W = 280.0                              # dp: the text's widest line at 100 % text
PAD_X, PAD_TOP, PAD_BOTTOM = 10.0, 6.0, 7.0   # dp
CUT, NICK = 8.0, 2.0                       # dp: the major and minor corner cuts
BODY = [0, 0, 0, 0.94]                     # the card's body (section 6)
TEXT_TINT = [1, 1, 1, 0.9]
FACE = ("lowpixel", 13, 16)                # a step under the settings rows' 14/18 labels: face, size, line height (dp)
# The control roles every row must explain; buttons explain themselves by
# their labels unless the table names them.
VALUE_ROLES = ("toggle", "slider", "choice", "number", "text")
# A fine slider's typed number shares its slider's tooltip.
SHARED_SUFFIXES = ("_number",)

# The settings pages' tooltips: control id -> language key.
TOOLTIPS = {
    "game_autoreload": "#str_233001",
    "game_autoswitch": "#str_233002",
    "game_decals": "#str_233003",
    "game_corpsesink": "#str_233004",
    "game_corpsetime": "#str_233005",
    "game_enhancedphysics": "#str_233006",
    "game_skipcinematics": "#str_233007",
    "game_tooltips": "#str_233008",
    "game_language": "#str_233009",
    "game_console": "#str_233010",
    "game_screenshotformat": "#str_233011",
    "game_screenshotnaming": "#str_234227",
    "game_screenshotclipboard": "#str_234228",
    "game_screenshotnotice": "#str_234229",
    "game_screenshotsound": "#str_234230",
    "game_storage": "#str_234231",
    "game_videoformat": "#str_233015",
    "game_videoquality": "#str_233016",
    "game_videofps": "#str_233017",
    "game_videoheight": "#str_233018",
    "game_videoaudio": "#str_233019",
    "game_videotiming": "#str_233020",
    "game_hudlayout": "#str_233021",
    "game_hudscale": "#str_233022",
    "game_hudwidth": "#str_233023",
    "game_hudinset": "#str_233024",
    "game_hudopacity": "#str_233025",
    "game_objectives": "#str_233026",
    "game_damagedirection": "#str_233027",
    "game_pickups": "#str_233028",
    "game_weaponstrip": "#str_233029",
    "game_customcrosshair": "#str_233030",
    "game_crosshair": "#str_233031",
    "game_crosshairsize": "#str_233032",
    "game_crosshaircolor": "#str_233033",
    "game_hitmarker": "#str_233034",
    "game_crosshairanimated": "#str_233035",
    "game_showgun": "#str_233036",
    "game_gunposition": "#str_233037",
    "game_gunx": "#str_233038",
    "game_guny": "#str_233039",
    "game_gunz": "#str_233040",
    "game_gunfov": "#str_233041",
    "game_gunfovadjust": "#str_233042",
    "game_weaponkick": "#str_233043",
    "game_viewkick": "#str_233044",
    "game_screenshake": "#str_233045",
    "game_cinematicshake": "#str_233046",
    "game_reducedflashing": "#str_233047",
    "game_opaquebacking": "#str_233048",
    "game_vr": "#str_233049",
    "game_vrseparateconfig": "#str_234251",
    "game_vrprofile": "#str_234252",
    "game_vraim": "#str_233050",
    "game_vrhand": "#str_233051",
    "game_vrturn": "#str_233052",
    "game_vrsnap": "#str_233053",
    "game_vrmove": "#str_233054",
    "game_vrroomscale": "#str_233055",
    "game_vrlaser": "#str_233056",
    "game_vrhaptics": "#str_233057",
    "game_vrtwohanded": "#str_233058",
    "game_vrvignette": "#str_233059",
    "game_vrcrouch": "#str_233060",
    "game_vrplayspace": "#str_233061",
    "game_vrbody": "#str_233062",
    "game_vrhud": "#str_233562",
    "game_vrhrtf": "#str_233571",
    "game_vrweaponpitch": "#str_234135",
    "game_vrweaponyaw": "#str_234137",
    "game_vrhudwidth": "#str_234139",
    # VR SETUP's rows on GAME OPTIONS (retained_vr) share the tab's tooltips.
    "vrsetup_playspace": "#str_233061",
    "vrsetup_turn": "#str_233052",
    "vrsetup_hand": "#str_233051",
    "vrsetup_vignette": "#str_233059",
    "vrsetup_hud": "#str_233562",
    "game_stereo3d": "#str_233063",
    "game_stereodepth": "#str_233064",
    "game_stereoconvergence": "#str_233065",
    "game_stereoswap": "#str_233066",
    "settings_preset": "#str_233067",
    "settings_autodetect": "#str_233068",
    "settings_backend": "#str_233069",
    "settings_gpu": "#str_233070",
    "settings_renderer": "#str_233071",
    "settings_restart_renderer": "#str_233072",
    "settings_ui_scale": "#str_233073",
    "settings_text_scale": "#str_233074",
    "settings_ui_aspect": "#str_233075",
    "settings_reset_sizes": "#str_233076",
    "settings_display_device": "#str_233077",
    "settings_multiscreen": "#str_233078",
    "settings_window_mode": "#str_233079",
    "settings_vsync": "#str_233080",
    "settings_framecap": "#str_233081",
    "settings_hdr": "#str_233578",
    "settings_hdr_peak": "#str_233579",
    "settings_hdr_paper": "#str_233580",
    "settings_hdr_calibration": "#str_233581",
    "hdr_calibration_peak": "#str_233579",
    "hdr_calibration_paper": "#str_233580",
    "hdr_calibration_sdr_curve": "#str_234163",
    "hdr_calibration_defaults": "#str_234166",
    "settings_window_width": "#str_233082",
    "settings_window_height": "#str_233083",
    "settings_display_mode": "#str_233084",
    "settings_custom_width": "#str_233085",
    "settings_custom_height": "#str_233086",
    "settings_display_refresh": "#str_233087",
    "settings_brightness": "#str_233088",
    "settings_resolution_scale": "#str_233089",
    "settings_msaa": "#str_233090",
    "settings_postaa": "#str_233091",
    "settings_anisotropy": "#str_233092",
    "settings_specular": "#str_233093",
    "settings_bump": "#str_233094",
    "settings_sky": "#str_233095",
    "settings_ambient_enabled": "#str_233096",
    "settings_ambient": "#str_233097",
    "settings_shadows": "#str_233098",
    # The reset marks of the rows a preset fills (retained_system.preset_mark).
    "settings_preset_reset": "#str_233099",
    "settings_msaa_reset": "#str_233099",
    "settings_postaa_reset": "#str_233099",
    "settings_anisotropy_reset": "#str_233099",
    "settings_shadows_reset": "#str_233099",
    "settings_bloom_reset": "#str_233099",
    "settings_ssao_reset": "#str_233099",
    "settings_tonemap_reset": "#str_233099",
    "settings_motionblur_reset": "#str_233099",
    "settings_depthoffield_reset": "#str_233099",
    "settings_crt_reset": "#str_233099",
    "settings_irradiance_reset": "#str_233099",
    "settings_specular_reset": "#str_233099",
    "settings_bump_reset": "#str_233099",
    "settings_sky_reset": "#str_233099",
    "settings_character_self_shadow": "#str_233100",
    "settings_irradiance": "#str_233101",
    "settings_lightgrid_preload": "#str_233102",
    "settings_bloom": "#str_233103",
    "settings_ssao": "#str_233104",
    "settings_tonemap": "#str_233105",
    "settings_motionblur": "#str_233106",
    "settings_depthoffield": "#str_233107",
    "settings_crt": "#str_233108",
    "settings_volumetrics": "#str_233597",
    "settings_volumetric_detail": "#str_233598",
    "settings_ssr": "#str_233599",
    "settings_ssgi": "#str_233600",
    "settings_ray_tracing": "#str_234119",
    "settings_dynamic_resolution": "#str_233601",
    "settings_dynamic_minimum": "#str_233602",
    "settings_gpu_skinning": "#str_233603",
    "settings_md5_subdivision": "#str_234130",
    "settings_apply": "#str_233109",
    "audio_volume": "#str_233110",
    "audio_music": "#str_233111",
    "audio_dialogue": "#str_233112",
    "audio_backend": "#str_233113",
    "audio_device": "#str_233114",
    "audio_eax": "#str_233115",
    "audio_speakers": "#str_233116",
    "audio_hrtf": "#str_233117",
    "audio_retail": "#str_233573",
    "game_subtitles": "#str_233118",
    "game_subtitlesize": "#str_233119",
    "game_subtitlebackground": "#str_233120",
    "game_subtitlespeakers": "#str_233121",
    "game_subtitleuntranscribed": "#str_233122",
    "controls_touch_layout": "#str_233123",
    "controls_touchcontrols": "#str_233405",
    "controls_touchpreset": "#str_233408",
    "controls_touchsize": "#str_233406",
    "controls_touchlook": "#str_233407",
    "controls_freelook": "#str_233124",
    "controls_invertmouse": "#str_233125",
    "controls_togglezoom": "#str_233126",
    "controls_scopesensitivity": "#str_233127",
    "controls_msensitivity": "#str_233128",
    "controls_mcpi": "#str_233129",
    "controls_msmooth": "#str_233130",
    "controls_mfilter": "#str_233131",
    "controls_maccel": "#str_233132",
    "controls_macceloffset": "#str_233133",
    "controls_maccelpower": "#str_233134",
    "controls_msenscap": "#str_233135",
    "controls_controller": "#str_233136",
    "controls_device": "#str_233137",
    "controls_test": "#str_233138",
    "controls_southpaw": "#str_233139",
    "controls_wheelsensitivity": "#str_233140",
    "controls_wheeloffset": "#str_233141",
    "controls_layout": "#str_233142",
    "controls_trigger": "#str_233143",
    "controls_togglecrouch": "#str_233144",
    "controls_alwaysrun": "#str_233145",
    "controls_context": "#str_233146",
    "controls_resetcontroller": "#str_233147",
    "controls_resetkeyboard": "#str_233148",
    "controls_rumble": "#str_233149",
    "controls_rumblescale": "#str_233150",
    "controls_triggerrumble": "#str_233151",
    "controls_adaptivetriggers": "#str_233152",
    "controls_directionalhits": "#str_233153",
    "controls_batterythreshold": "#str_233154",
    "controls_batteryscale": "#str_233155",
    "controls_light": "#str_233156",
    "controls_playerlight": "#str_233157",
    "controls_batterynotice": "#str_233158",
    "controls_promptstyle": "#str_233159",
    "controls_swapconfirm": "#str_233160",
    "controls_response": "#str_233161",
    "controls_turnspeed": "#str_233162",
    "controls_pitchspeed": "#str_233163",
    "controls_lookcurve": "#str_233164",
    "controls_invertlook": "#str_233165",
    "controls_turnboost": "#str_233166",
    "controls_aimassist": "#str_233167",
    "controls_lookdeadzone": "#str_233168",
    "controls_lookouterzone": "#str_233169",
    "controls_movedeadzone": "#str_233170",
    "controls_moveouterzone": "#str_233171",
    "controls_moveshape": "#str_233172",
    "controls_movecurve": "#str_233173",
    "controls_gyro": "#str_233174",
    "controls_gyroturn": "#str_233175",
    "controls_gyrotilt": "#str_233176",
    "controls_gyrospace": "#str_233177",
    "controls_gyroactive": "#str_233178",
    "controls_gyroinvertturn": "#str_233179",
    "controls_gyroinverttilt": "#str_233180",
    "controls_gyrotightening": "#str_233181",
    "controls_gyropointer": "#str_233182",
    "controls_gyrocalibrate": "#str_233183",
    "controls_touchpad": "#str_233184",
    "controls_touchpadsensitivity": "#str_233185",
    "controls_touchscreen": "#str_233186",
    # Multiplayer's Create Server page (the Create Server audit, 30 November
    # 2026): every setting and VIEW LOCAL SERVER BAN LIST's row.
    "create-gametype": "#str_233900",
    "create-matchtype": "#str_233901",
    "create-fraglimit": "#str_233902",
    "create-capturelimit": "#str_233903",
    "create-controltime": "#str_233904",
    "create-timelimit": "#str_233905",
    "create-tourneylimit": "#str_233906",
    "create-roundlimit": "#str_233907",
    "create-roundtime": "#str_233908",
    "create-maxplayers": "#str_233909",
    "create-minplayers": "#str_233910",
    "create-bots": "#str_233911",
    "create-botskill": "#str_233912",
    "create-autojoin": "#str_234126",
    "create-ownerautojoin": "#str_234127",
    "create-warmup": "#str_233913",
    "create-ready": "#str_233914",
    "create-readyshare": "#str_233915",
    "create-countdown": "#str_233916",
    "create-reviewtime": "#str_233917",
    "create-maprotation": "#str_233918",
    "create-mapcycle": "#str_233919",
    "create-mapqueue": "#str_233920",
    "create-mappick": "#str_233921",
    "create-announce": "#str_233922",
    "create-ruleset": "#str_233923",
    "create-grapple": "#str_233924",
    "create-weaponstay": "#str_233925",
    "create-buying": "#str_233926",
    "create-teamdamage": "#str_233927",
    "create-autobalance": "#str_233928",
    "create-shuffle": "#str_233929",
    "create-teamlock": "#str_233930",
    "create-overtime": "#str_233931",
    "create-mercy": "#str_233932",
    "create-forfeit": "#str_233933",
    "create-timeouts": "#str_233934",
    "create-timeoutlength": "#str_233935",
    "create-pausedisconnect": "#str_233936",
    "create-rejoin": "#str_233937",
    "create-spectators": "#str_233938",
    "create-spectatorlock": "#str_233939",
    "create-spectatorchat": "#str_233940",
    "create-casteraccess": "#str_233941",
    "create-itemtimers": "#str_233942",
    "create-hitfeedback": "#str_233943",
    "create-aimassist": "#str_233944",
    "create-maxbrightskin": "#str_233945",
    "create-forcedmodels": "#str_233946",
    "create-preset": "#str_233947",
    "create-instagib": "#str_233948",
    "create-quadhog": "#str_233949",
    "create-vampiric": "#str_233950",
    "create-frenzy": "#str_233951",
    "create-weaponarena": "#str_233952",
    "create-powerups": "#str_233953",
    "create-weaponrespawn": "#str_233954",
    "create-selfdamage": "#str_233955",
    "create-knockback": "#str_233956",
    "create-falldamage": "#str_233957",
    "create-name": "#str_233958",
    "create-motd": "#str_233959",
    "create-lan": "#str_233960",
    "create-dedicated": "#str_233961",
    "create-usepass": "#str_233962",
    "create-password": "#str_233963",
    "create-peraddress": "#str_233964",
    "create-inactivity": "#str_233965",
    "create-rconpassword": "#str_233966",
    "create-adminpassword": "#str_233967",
    "create-refpassword": "#str_233968",
    "create-banlist": "#str_233969",
    "create-voting": "#str_233970",
    "create-votepercent": "#str_233971",
    "create-votelimit": "#str_233972",
    "create-spectatorvote": "#str_233973",
    "create-tickrate": "#str_233974",
    "create-rate": "#str_233975",
    "create-pure": "#str_233976",
    "create-servermods": "#str_233977",
    "create-voice": "#str_233978",
    "create-identity": "#str_233979",
    "create-ranking": "#str_233980",
    "create-matchlog": "#str_233981",
    "create-hordewaves": "#str_233982",
    "create-hordelives": "#str_233983",
    "create-hordestartwave": "#str_233990",
    "create-hordedifficulty": "#str_233989",
    "create-hordeawakening": "#str_233984",
    "create_reset": "#str_233997",
    # Multiplayer Preferences (guis/menu/mp_preferences.rui).
    "mpprefs_weaponorder": "#str_234055",
    "mpprefs_autojoin": "#str_234056",
    "mpprefs_deathcamera": "#str_234057",
    "mpprefs_playerlean": "#str_234058",
    "mpprefs_predictswitch": "#str_234059",
    "mpprefs_precachemodels": "#str_234060",
    "mpprefs_autodemo": "#str_234061",
    "mpprefs_autoss": "#str_234062",
    "mpprefs_autostats": "#str_234063",
    "mpprefs_identity": "#str_234064",
    "mpprefs_downloads": "#str_234065",
    "mpprefs_maxrate": "#str_234066",
    "mpprefs_lagometer": "#str_234067",
    "mpprefs_followview": "#str_234068",
    "mpprefs_spectatorspeed": "#str_234069",
    "mpprefs_chaserange": "#str_234070",
    "mpprefs_chaseheight": "#str_234071",
    "mpprefs_announcer": "#str_234072",
    "mpprefs_announcervolume": "#str_234073",
    "mpprefs_ambientvolume": "#str_234074",
    "mpprefs_hitsound": "#str_234075",
    "mpprefs_voicecapture": "#str_234076",
    "mpprefs_voicesend": "#str_234077",
    "mpprefs_voicereceive": "#str_234078",
    "mpprefs_voicevolume": "#str_234079",
    "mpprefs_voicemic": "#str_234080",
    "mpprefs_voiceecho": "#str_234081",
    "mpprefs_objectivemarkers": "#str_234082",
    "mpprefs_crosshairnames": "#str_234083",
    "mpprefs_crosshairammo": "#str_234084",
    "mpprefs_itemtimers": "#str_234085",
    "mpprefs_teamlocations": "#str_234086",
    "mpprefs_localclock": "#str_234087",
    "mpprefs_showspeed": "#str_234088",
    "mpprefs_showinput": "#str_234089",
    "mpprefs_horderadar": "#str_234090",
    "mpprefs_radarscale": "#str_234091",
    "mpprefs_radarrange": "#str_234092",
    "mpprefs_damagenumbers": "#str_234093",
    "mpprefs_damagenumberstyle": "#str_234094",
    "mpprefs_damagenumberscale": "#str_234095",
    "mpprefs_scoreplums": "#str_234096",
    "mpprefs_chattime": "#str_234097",
    "mpprefs_chatlines": "#str_234098",
    "mpprefs_chatalpha": "#str_234099",
    "mpprefs_chatscale": "#str_234100",
    "mpprefs_forcemodel": "#str_234101",
    "mpprefs_forcemarine": "#str_234102",
    "mpprefs_forcestrogg": "#str_234103",
    "mpprefs_enemy_outline": "#str_234104",
    "mpprefs_enemy_rimlight": "#str_234105",
    "mpprefs_enemy_color": "#str_234106",
    "mpprefs_enemy_brightskin": "#str_234107",
    "mpprefs_enemy_brightskin_color": "#str_234108",
    "mpprefs_outline_width": "#str_234109",
    "mpprefs_team_outline": "#str_234110",
    "mpprefs_team_rimlight": "#str_234111",
    "mpprefs_team_color": "#str_234112",
    "mpprefs_team_brightskin": "#str_234113",
    "mpprefs_team_brightskin_color": "#str_234114",
    "mpprefs_simpleitems": "#str_233012",
    "mpprefs_playershadows": "#str_234115",
    "mpprefs_itemshadows": "#str_234116",
}
LABEL = "#str_233000"                      # Menu Tooltips, the ACCESSIBILITY tab's row that turns them off
# The pages whose rows explain themselves; their modals' buttons are left out.
PAGES = ("game", "system", "audio", "controls", "createserver", "mp_preferences")


def _f(fraction: float, dp: float = 0.0) -> dict:
    return {"fraction": fraction, "dp": dp}


def card_frame() -> dict:
    """The small popover's plate, drawn in fractions of the card's box so it
    fits whatever the text needs."""
    edge = 0.5   # the rail's centre, half its width in from the box
    w, h = _f(1, -edge), _f(1, -edge)
    outline = [(NICK + edge, edge), (_f(1, -CUT - edge), edge), (w, CUT + edge), (w, _f(1, -NICK - edge)),
               (_f(1, -NICK - edge), h), (CUT + edge, h), (edge, _f(1, -CUT - edge)), (edge, NICK + edge)]
    return vector(f"{CARD}-frame", {**b.FULL, "pointer-events": keyword("none")}, [
        path("body", outline, fill=solid(BODY)),
        path("rail", outline, stroke=stroke(solid(rgb(RAIL_CARD, 0.85)), 1)),
        # A second rail inside the top-trailing cut: the 45-degree motif.
        path("chevron", [(_f(1, -CUT - 5), edge), (_f(1, -edge), CUT + 5)], closed=False,
             stroke=stroke(solid(rgb(RAIL_CARD, 0.45)), 1)),
    ])


def card(doc_state: dict, bindings: list, *, touch: bool = False) -> tuple:
    """The tooltip card, its entrance and its exit, for a document's root."""
    doc_state[STATE] = {"type": "string", "initial": ""}
    doc_state[ENABLED] = {"type": "boolean", "initial": True, "cvar": "ui_tooltips"}
    face, size, line = ("lowpixel", 15, 20) if touch else FACE
    pad_x, pad_top, pad_bottom = (12.0, 9.0, 10.0) if touch else (PAD_X, PAD_TOP, PAD_BOTTOM)
    max_w = 320.0 if touch else MAX_W + 2 * pad_x
    text = label(f"{CARD}-text", PLACEHOLDER, {"position": keyword("relative"), "display": keyword("block"),
                                              **typeface(face, size, line, TEXT_TINT), "white-space": keyword("normal")})
    node = group(CARD, {**absolute(left=0, top=0), "width": keyword("auto"), "max-width": length(max_w),
                        **({"box-sizing": keyword("border-box")} if touch else {}),
                        "padding-left": length(pad_x), "padding-right": length(pad_x),
                        "padding-top": length(pad_top), "padding-bottom": length(pad_bottom),
                        "display": keyword("none"), "pointer-events": keyword("none"), "opacity": number(1),
                        "transform": transform()},
                 [card_frame(), text])
    bindings.append({"id": f"{CARD}-text.text", "node": f"{CARD}-text", "property": "text", "value": {"state": STATE}})
    bindings.append({"id": f"{CARD}.display", "node": CARD, "property": "display", "value": {"op": "select", "args": [
        {"op": "&&", "args": [{"state": ENABLED}, {"op": "!=", "args": [{"state": STATE}, ""]}]}, "block", "none"]}})
    enter = {"id": ENTER, "durationMs": ENTER_MS, "tracks": [
        track(CARD, "opacity", [(0, number(0)), (ENTER_MS, number(1))]),
        track(CARD, "transform", [(0, transform(ty=DRIFT), EASE_OUT), (ENTER_MS, transform())]),
    ]}
    # The runtime keeps the text while this plays, then empties it.
    leave = {"id": LEAVE, "durationMs": LEAVE_MS, "tracks": [
        track(CARD, "opacity", [(0, number(1)), (LEAVE_MS, number(0))]),
    ]}
    return node, enter, leave


def _controls(node: dict):
    if node.get("control"):
        yield node
    for child in node.get("children", []):
        yield from _controls(child)


def _modal_controls(node: dict, inside: bool = False):
    inside = inside or "modal" in node
    if inside and node.get("control"):
        yield node["id"]
    for child in node.get("children", []):
        yield from _modal_controls(child, inside)


def with_tooltips(result: dict, *, touch: bool = False) -> dict:
    """A built settings page whose rows name their tooltips, with the card
    over the page as the root's last child."""
    in_modal = set(_modal_controls(result["root"]))
    named, missing = set(), []
    for node in _controls(result["root"]):
        ident, control = node["id"], node["control"]
        owner = next((ident[:-len(suffix)] for suffix in SHARED_SUFFIXES if ident.endswith(suffix) and ident[:-len(suffix)] in TOOLTIPS),
                     ident)
        if owner in TOOLTIPS and ident not in in_modal:
            control["tooltip"] = TOOLTIPS[owner]
            named.add(owner)
        elif ident.startswith("create-") and ident.endswith("_reset") and ident not in in_modal:
            control["tooltip"] = "#str_233996"
        elif control.get("role") in VALUE_ROLES and ident not in in_modal:
            missing.append(ident)
    if missing:
        raise SystemExit(f"{result['id']}: settings rows without a tooltip: {', '.join(missing)}")
    if not named:
        raise SystemExit(f"{result['id']}: no row names a tooltip")
    state = result.setdefault("state", {})
    bindings = result.setdefault("bindings", [])
    node, enter, leave = card(state, bindings, touch=touch)
    result.setdefault("timelines", []).extend((enter, leave))
    result["root"].setdefault("children", []).append(node)
    result["tooltip"] = {"state": STATE, "card": CARD, "enter": ENTER, "leave": LEAVE}
    return result


def check_table(documents: dict) -> None:
    """Every table entry names a row one of the pages has."""
    present = {node["id"] for name in PAGES for node in _controls(documents[name]["root"])}
    stale = sorted(ident for ident in TOOLTIPS if ident not in present)
    if stale:
        raise SystemExit("tooltips for rows no settings page has: " + ", ".join(stale))
