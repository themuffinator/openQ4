"""The retained SYSTEM settings page (docs/dev/ui-visual-design.md sections 6,
7, 9 and 13.7; UI-01; docs/dev/ui/system-settings-contract.md): the
SETTINGS page's DISPLAY section as a sub-page (retained_settings_rows), its
settings on five tabs of at most two columns: GRAPHICS (performance and
rendering back end | interface sizes), SCREEN (display and frame pacing |
display sizing), IMAGE QUALITY (resolution, anti-aliasing and filtering |
rendering), EFFECTS (lighting | post-processing) and EXPERIMENTAL (the
renderer's opt-in previews: advanced lighting | performance), whose rows,
like HDR Output's, apply at once. Both anti-aliasing rows
stand on IMAGE QUALITY, and the four settings the performance presets set
that players most often change by hand have rows of their own: Frame Rate
Cap, Anisotropic Filtering, Shadows and Motion Blur (the settings tree
audit of 20 November 2026). They edit catalog settings the presets already
fill, so the settings catalog is unchanged.

Shadows is one choice over the presets' shadow ladder (ShadowQuality in
src/framework/PerformancePreset.h): Off, Original and four shadow-map levels,
each a whole recipe of the shadow settings a preset writes, so a preset and
the row name the same six levels; a mix no level names reads Custom.

A row that no longer holds its preset's value shows a reset mark before its
label, a small button that returns that row to the preset, and Performance
Preset then reads Custom with a mark that returns every row. The preset's
values come from the tables in src/framework/PerformancePreset.cpp, read here
when the page is generated. Frame Rate Cap is the display's, not a quality
level (Auto-Detect sets it to the refresh rate), so it never counts.

Unlike the other settings pages, nothing here applies at once. Every row edits
the settings service's draft (settings.system.edit and its kin, the service's
settings.* state), and APPLY CHANGES, under the columns beside the service's
message, applies the draft; a display change then asks Keep or Revert, which
reverts by itself after the service's 15 s countdown. Back, or the Menu
button with nothing to apply, leaves; with a draft not applied it asks first
(Apply changes, Keep editing, Discard changes). The Menu button applies a
draft. Performance Preset and Auto-Detect fill the draft from the shared
framework presets; the renderer back end and device lists, the display,
resolution and refresh lists are the service's. The window and custom sizes
take typed whole numbers, and Brightness and Ambient brightness pair their
slider with a typed number, which the adapter holds as number drafts until
they are committed.

The session opens the page over the screen that asked for it
(idSessionLocal::OpenSystemSettings): from the SETTINGS page it goes one
level deeper as the other settings pages do, and its Back climbs out onto
DISPLAY. A page that is missing or invalid leaves the stock SYSTEM page in
use."""
from __future__ import annotations

import math
import re
from pathlib import Path

from build_retained_screens import (OLIVE, ORANGE, U, VALUE, Document, absolute, colour, device_is, fixed_text, group, keyword, label,
                                    length, linear, number, path, rgb, solid, stroke, text_width, typeface, vector)
from retained_difficulty import primary_plate
from retained_mp_menus import PLACEHOLDER, any_text, choice_popup, row_face, row_states, value_row, wrapped_width
from retained_settings_rows import (COLUMN_W, CONTENT_LEFT, CONTENT_W, ROW_PITCH, ROWS_TOP, button_row, heading, row_chrome,
                                    settings_subpage, value_column)
import system_display_catalog

PREFIX = "settings"
BODY = "settings-body"                    # the pages' bounds, where every list unfolds
SLOTS = 12                                # rows a column holds above APPLY CHANGES
FOOTER_TOP = ROWS_TOP + SLOTS * ROW_PITCH + 6   # u: the message and APPLY CHANGES
APPLY_H = 30.0                            # u: APPLY CHANGES, a 45 dp target
APPLY_TEXT = 20.0                         # dp
NUMBER_W = 66.0                           # dp: a slider's paired number field
ERROR_TINT = [0.8941, 0.4275, 0.3373, 1]
NOTE_FACE = ("lowpixel", 14, [1, 1, 1, 0.6])
NOTE_W = U * COLUMN_W - 29                # dp: a note under the label column, to the row's end
NOTE_LINE = 18.0                          # dp: a note's leading, two lines to a slot
DIALOG_W = 35                             # em: the dialogs grow with the text size

# The settings service's catalog: each setting's draft and baseline state
# (SystemSettingsHost::Schema()), its type and initial value.
CATALOG = {
    **{key: ("string", "") for key in ("com_performancePreset", "r_renderer", "r_rendererBenchmarkPreset", "r_renderApi",
                                       "r_renderDevice")},
    **{key: ("boolean", False) for key in (
        "r_bloom", "r_borderless", "r_crt", "r_fullscreen", "r_fullscreenDesktop", "r_hdrToneMap", "r_lightGridPreload", "r_shadows",
        "r_skipBump", "r_skipSky", "r_skipSpecular", "r_ssao", "r_useLightGrid", "ui_aspectCorrection", "image_downSize",
        "image_downSizeBump", "image_downSizeSpecular", "image_ignoreHighQuality", "image_writeGeneratedImages", "r_motionBlur",
        "r_shadowMapCSM", "r_shadowMapProjectedCSM", "r_shadowMapCascadeStabilize", "r_motionBlurObjectVectors",
        "r_shadowMapHashedAlpha", "r_shadowMapTranslucentReceivers", "r_useShadowMap", "s_useEAXReverb",
        "r_shadowMapCharacterSelfShadow", "r_depthOfField")},
    **{key: ("boolean", True) for key in ("r_shadowMapPointLights", "r_hdrSceneTarget")},
    **{key: ("number", 0) for key in (
        "r_brightness", "r_customHeight", "r_customWidth", "r_displayRefresh", "r_forceAmbient", "r_mode", "r_multiSamples",
        "r_multiScreen", "r_postAA", "r_screen", "r_screenFraction", "r_swapInterval", "r_windowHeight", "r_windowWidth",
        "com_machineSpec", "com_maxfps", "image_anisotropy", "image_downSizeBumpLimit", "image_downSizeLimit",
        "image_downSizeSpecularLimit", "image_usePrecompressedTextures", "r_rendererUploadFrameBuffers", "r_rendererUploadMegs",
        "r_shadowMapMaxUpdatesPerView", "r_shadowMapCascadeCount", "r_shadowMapPointFilterMode", "image_picmip", "r_shadowMapSize",
        "s_maxEmitterChannels", "s_maxSoundsPerShader", "s_numberOfSpeakers", "r_ssaoMethod")},
    "r_shadowMapPointSize": ("number", 512), "r_shadowMapFilterTaps": ("number", 9), "r_shadowMapPointFilterTaps": ("number", 9),
    "r_shadowMapFilterMode": ("number", 2), "r_shadowMapAtlasSize": ("number", 4096), "r_ssaoSamples": ("number", 20),
    "r_bloomMipCount": ("number", 5), "r_motionBlurSamples": ("number", 8), "ui_retainedScale": ("number", 1),
    "ui_retainedTextScale": ("number", 1),
}
# The settings the page edits through settings.system.edit, each its input.
EDITS = ("com_performancePreset", "r_bloom", "r_borderless", "r_brightness", "r_crt", "r_customHeight", "r_customWidth", "r_forceAmbient",
         "r_fullscreen", "r_fullscreenDesktop", "r_hdrToneMap", "r_lightGridPreload", "r_multiSamples", "r_multiScreen", "r_postAA",
         "r_renderer", "r_screenFraction", "r_shadows", "r_skipBump", "r_skipSky", "r_skipSpecular", "r_ssao", "r_swapInterval",
         "r_useLightGrid", "r_windowHeight", "r_windowWidth", "ui_aspectCorrection", "com_machineSpec", "com_maxfps",
         "image_anisotropy", "image_downSize", "image_downSizeBump", "image_downSizeBumpLimit", "image_downSizeLimit",
         "image_downSizeSpecular", "image_downSizeSpecularLimit", "image_ignoreHighQuality", "image_usePrecompressedTextures",
         "image_writeGeneratedImages", "r_motionBlur", "r_rendererBenchmarkPreset", "r_rendererUploadFrameBuffers",
         "r_rendererUploadMegs", "r_shadowMapMaxUpdatesPerView", "r_shadowMapSize", "r_useShadowMap", "s_maxEmitterChannels",
         "s_maxSoundsPerShader", "s_numberOfSpeakers", "s_useEAXReverb", "ui_retainedScale", "ui_retainedTextScale",
         "r_shadowMapCharacterSelfShadow", "r_depthOfField")
RENDER_SLOTS = 32                         # the renderer device list (RenderingSettings)
# HDR Output's levels in nits, 0 automatic (FindPlayerSetting, UserInterfaceRetained.cpp).
HDR_PEAK_LEVELS = (0, 400, 600, 800, 1000, 1500, 2000, 4000)
HDR_PAPER_LEVELS = (0, 80, 120, 160, 200, 250, 300, 400)
# EXPERIMENTAL's check boxes, each a Boolean CVar the renderer follows from
# the next frame, and its two lists (FindPlayerSetting, UserInterfaceRetained.cpp).
EXPERIMENTAL_SWITCHES = ("r_rendererFroxelVolumetrics", "r_rendererSSR", "r_rendererSSGI", "r_rendererDynamicResolution",
                         "r_gpuSkinning")
VOLUMETRIC_RESOLUTIONS = (2, 1)           # half resolution, upsampled; full
RAY_TRACING_MODES = (0, 1, 2)             # off, hybrid, path traced
MD5_SUBDIVISION_LEVELS = (0, 1, 2)        # off, medium (4x tris), high (16x tris)
DYNAMIC_MINIMUM_SCALES = (50, 60, 70, 75, 85)


def preset_tables() -> tuple[list, dict]:
    """The shadow ladder and the presets as src/framework/PerformancePreset.cpp
    holds them: each level and preset its fields by name."""
    framework = Path(__file__).resolve().parents[2] / "src" / "framework"
    header = (framework / "PerformancePreset.h").read_text(encoding="utf-8")
    source = re.sub(r"//[^\n]*", "", (framework / "PerformancePreset.cpp").read_text(encoding="utf-8"))
    names = re.search(r"enum ShadowQualityLevel : int \{(.*?)\};", header, re.S).group(1)
    levels = {name.strip(): index for index, name in enumerate(names.split(","))}

    def table(struct: str, array: str) -> list:
        fields = re.findall(r"^\s*(?:const char \*|int )(\w+);", re.search(r"struct %s \{(.*?)\n\};" % struct, header, re.S).group(1), re.M)
        body = re.search(r"static const std::array<%s,\w+> %s\{\{(.*?)\n\}\};" % (struct, array), source, re.S).group(1)
        rows = []
        for row in re.findall(r"\{([^{}]*)\}", body):
            values = [value.strip() for value in row.split(",")]
            if len(values) != len(fields):
                raise SystemExit(f"PerformancePreset.cpp: {values[0]} has {len(values)} values for {len(fields)} fields of {struct}")
            rows.append({field: value[1:-1] if value.startswith('"') else levels[value] if value in levels else int(value)
                         for field, value in zip(fields, values)})
        return rows
    ladder = table("ShadowQuality", "ShadowLevels")
    presets = {row["name"]: row for row in table("PerformancePreset", "Presets")}
    if len(ladder) != len(levels) or [row["name"] for row in ladder] != ["off", "original", "low", "medium", "high", "ultra"]:
        raise SystemExit("PerformancePreset.cpp: the shadow ladder is not off, original, low, medium, high, ultra")
    return ladder, presets


SHADOW_LEVELS, PRESETS = preset_tables()
PROFILES = tuple(PRESETS)
if PROFILES != ("minimum", "lowpower", "low", "performance", "balanced", "enhanced", "quality", "ultra", "maximum"):
    raise SystemExit(f"PerformancePreset.cpp: the page's preset list (#str_229977) does not name {PROFILES}")
DEFAULT_PROFILE = "balanced"              # PerformancePresetDefaultName
# The settings a shadow level writes: each its ShadowQuality field.
SHADOW_SETTINGS = (("r_shadows", "shadows"), ("r_useShadowMap", "useShadowMap"), ("r_shadowMapPointLights", "pointLights"),
                   ("r_shadowMapSize", "size"), ("r_shadowMapPointSize", "pointSize"), ("r_shadowMapFilterTaps", "filterTaps"),
                   ("r_shadowMapPointFilterTaps", "pointFilterTaps"), ("r_shadowMapFilterMode", "filterMode"),
                   ("r_shadowMapPointFilterMode", "pointFilterMode"), ("r_shadowMapAtlasSize", "atlasSize"),
                   ("r_shadowMapCSM", "csm"), ("r_shadowMapProjectedCSM", "projectedCSM"))
SHADOW_CUSTOM = len(SHADOW_LEVELS)        # the Shadows row's value for a mix no level names
# The service's values as presentation variables: each its name and state.
PRESENTED = (("open", "settings.open"), ("dirty", "settings.dirty"), ("busy", "settings.busy"), ("canApply", "settings.canApply"),
             ("phase", "settings.phase"), ("message", "settings.message"), ("request", "settings.request"),
             ("canConfirm", "settings.canConfirm"), ("canRevert", "settings.canRevert"), ("canRetry", "settings.canRetry"),
             ("remaining", "settings.remaining"), ("confirmationVisible", "settings.confirmationVisible"),
             ("discardVisible", "page.discardVisible"),
             *[(f"{side}{name}", f"settings.{side}.{key}") for name, key in (
                 ("Brightness", "r_brightness"), ("Shadows", "r_shadows"), ("PostAA", "r_postAA"), ("Bloom", "r_bloom"),
                 ("SSAO", "r_ssao"), ("Tonemap", "r_hdrToneMap"), ("CRT", "r_crt"), ("Irradiance", "r_useLightGrid"),
                 ("ResolutionScale", "r_screenFraction"), ("UIAspect", "ui_aspectCorrection"), ("VSync", "r_swapInterval"),
                 ("Preset", "com_performancePreset"), ("UIScale", "ui_retainedScale"), ("TextScale", "ui_retainedTextScale"),
                 ("Fullscreen", "r_fullscreen"), ("Borderless", "r_borderless"), ("FullscreenPolicy", "r_fullscreenDesktop"),
                 ("MSAA", "r_multiSamples")) for side in ("draft", "baseline")],
             ("msaaAvailable", "settings.msaaAvailable"),
             *[(f"{side}{name}", f"settings.{side}.{key}") for name, key in (
                 ("WindowWidth", "r_windowWidth"), ("WindowHeight", "r_windowHeight"), ("CustomWidth", "r_customWidth"),
                 ("CustomHeight", "r_customHeight"), ("Mode", "r_mode")) for side in ("draft", "baseline")],
             ("numberDraftsPending", "ui.numberDraftsPending"),
             *[(f"{side}{name}", f"settings.{side}.{key}") for name, key in (
                 ("LightGridPreload", "r_lightGridPreload"), ("Renderer", "r_renderer"), ("DisplayDevice", "r_screen"),
                 ("MultiScreen", "r_multiScreen"), ("Refresh", "r_displayRefresh")) for side in ("draft", "baseline")])


def st(key: str) -> dict:
    return {"state": key}


def op(name: str, *args) -> dict:
    return {"op": name, "args": list(args)}


def both(*terms) -> dict:
    """Terms joined by && from the left, as the service's conditions read."""
    result = terms[0]
    for term in terms[1:]:
        result = op("&&", result, term)
    return result


def no(term) -> dict:
    return op("!", term)


EDITING = op("&&", st("settings.open"), op("==", st("settings.phase"), 1))
IDLE = op("&&", no(st("settings.busy")), no(st("settings.confirmationVisible")))
# Editable while the draft is open and nothing is under way: `LIVE` while
# no dialog shows either, `QUIET` while no number draft is pending as well.
EDITABLE = both(EDITING, no(st("settings.busy")))
LIVE = both(EDITABLE, no(st("settings.confirmationVisible")), no(st("page.discardVisible")))
QUIET = both(LIVE, no(st("ui.numberDraftsPending")))
CAN_APPLY = op("&&", st("settings.canApply"), no(st("ui.numberDraftsPending")))
DISCARD_OPEN = op("&&", st("page.discardVisible"), IDLE)
# Discard closes an open draft, or the page itself with number drafts
# pending after the draft has closed.
DISCARD_LIVE = op("&&", DISCARD_OPEN, op("||", EDITING, both(no(st("settings.open")), op("==", st("settings.phase"), 0),
                                                             st("ui.numberDraftsPending"))))
APPLY_EXIT = both(DISCARD_OPEN, EDITING, st("settings.dirty"), CAN_APPLY)
SPAN_ALLOWED = op("&&", st("settings.display.spanAvailable"), op("||", op("&&", st("settings.draft.r_fullscreen"),
                                                                         st("settings.draft.r_fullscreenDesktop")),
                                                               op("&&", no(st("settings.draft.r_fullscreen")),
                                                                  st("settings.draft.r_borderless"))))
# The Window Mode the draft holds (#264): 0 Windowed, 1 Borderless,
# 2 Fullscreen, 3 Exclusive Fullscreen.
WINDOW_MODE = op("select", st("settings.draft.r_fullscreen"), op("select", st("settings.draft.r_fullscreenDesktop"), 2, 3),
                 op("select", st("settings.draft.r_borderless"), 1, 0))
EXCLUSIVE_LISTS = op("&&", st("settings.display.available"), no(st("settings.draft.r_fullscreenDesktop")))


def dim(enabled, low: float = 0.4) -> dict:
    return op("select", enabled, 1, low)


def typed(key: str, value):
    """`value` as the setting's type: the tables hold switches as 0 and 1."""
    return bool(value) if CATALOG[key][0] == "boolean" else value


def by_level(level, key: str, field: str):
    """The value `key` takes at the shadow level the expression `level` gives."""
    values = [typed(key, row[field]) for row in SHADOW_LEVELS]
    result = values[-1]
    for index in range(len(values) - 2, -1, -1):
        result = op("select", op("==", level, index), values[index], result)
    return result


def by_preset(values: dict):
    """One of `values` (a literal for each preset) by the draft's preset; a
    name the page does not know reads as the default preset."""
    result = values[DEFAULT_PROFILE]
    for name in reversed(PROFILES):
        if values[name] != result or type(values[name]) is not type(result):
            result = op("select", op("==", st("settings.draft.com_performancePreset"), name), values[name], result)
    return result


def preset_value(key: str, field: str):
    return by_preset({name: typed(key, PRESETS[name][field]) for name in PROFILES})


def shadow_level() -> dict:
    """The shadow level the draft holds (ShadowQualityFor): Off and Original
    by their switches alone, a shadow-map level by every value, else Custom."""
    draft = lambda key: st(f"settings.draft.{key}")
    maps = SHADOW_CUSTOM
    for index in range(len(SHADOW_LEVELS) - 1, 1, -1):
        match = both(*[op("==", draft(key), typed(key, SHADOW_LEVELS[index][field])) for key, field in SHADOW_SETTINGS[2:]])
        maps = op("select", match, index, maps)
    return op("select", draft("r_shadows"), op("select", draft("r_useShadowMap"), maps, 1), 0)


def shadow_patch(level) -> dict:
    """A shadow level's whole recipe as one draft patch. A shadow-map budget
    makes moving shadows stale, so a level chosen here never keeps one, and
    the cascade settings every preset writes go with it."""
    return {**{key: by_level(level, key, field) for key, field in SHADOW_SETTINGS},
            "r_shadowMapMaxUpdatesPerView": 0, "r_shadowMapCascadeCount": 4, "r_shadowMapCascadeStabilize": True}


def preset_rows() -> dict:
    """The rows a preset fills: each whether the draft has left the preset's
    value, and the patch that returns it."""
    draft = lambda key: st(f"settings.draft.{key}")
    rows = {}
    for ident, key, field in (("settings_msaa", "r_multiSamples", "multiSamples"), ("settings_postaa", "r_postAA", "postAA"),
                              ("settings_anisotropy", "image_anisotropy", "anisotropy"), ("settings_bloom", "r_bloom", "bloom"),
                              ("settings_ssao", "r_ssao", "ssao"), ("settings_tonemap", "r_hdrToneMap", "hdrToneMap"),
                              ("settings_motionblur", "r_motionBlur", "motionBlur"),
                              ("settings_depthoffield", "r_depthOfField", "depthOfField"), ("settings_crt", "r_crt", "crt"),
                              ("settings_irradiance", "r_useLightGrid", "useLightGrid")):
        rows[ident] = (op("!=", draft(key), preset_value(key, field)), {key: preset_value(key, field)})
    # The presets request the HDR scene target with tone mapping.
    rows["settings_tonemap"][1]["r_hdrSceneTarget"] = preset_value("r_hdrSceneTarget", "hdrToneMap")
    # Every preset turns specular, bump maps and the sky back on.
    for ident, key in (("settings_specular", "r_skipSpecular"), ("settings_bump", "r_skipBump"), ("settings_sky", "r_skipSky")):
        rows[ident] = (draft(key), {key: False})
    level = by_preset({name: PRESETS[name]["shadowQuality"] for name in PROFILES})
    rows["settings_shadows"] = (op("!=", shadow_level(), level), {
        **{key: by_preset({name: typed(key, SHADOW_LEVELS[PRESETS[name]["shadowQuality"]][field]) for name in PROFILES})
           for key, field in SHADOW_SETTINGS},
        "r_shadowMapMaxUpdatesPerView": by_preset({name: PRESETS[name]["shadowMapMaxUpdates"] for name in PROFILES})})
    return rows


def page_state() -> dict:
    """Every state the page declares: the service's settings.* schema
    (UI_SettingsStateSchema), the adapter's number drafts and the page's own."""
    state = {}
    for key, (kind, initial) in CATALOG.items():
        state[f"settings.draft.{key}"] = {"type": kind, "initial": initial}
        state[f"settings.baseline.{key}"] = {"type": kind, "initial": initial}
    for key in ("open", "dirty", "busy", "canApply", "canConfirm", "canRevert", "canRetry", "confirmationVisible"):
        state[f"settings.{key}"] = {"type": "boolean", "initial": False}
    state.update({
        "settings.phase": {"type": "number", "initial": 0}, "settings.remaining": {"type": "number", "initial": 0},
        "settings.request": {"type": "string", "initial": ""}, "settings.message": {"type": "string", "initial": "#str_230007"},
        "page.discardVisible": {"type": "boolean", "initial": False},
        "ui.numberDraftsPending": {"type": "boolean", "initial": False},
        "ui.numberDraftMessage": {"type": "string", "initial": "#str_230007"},
        "settings.msaaAvailable": {"type": "boolean", "initial": False},
        "soft_focus": {"type": "boolean", "initial": False, "cvar": "ui_retainedSoftFocus"},
    })
    for key in ("committed", "mapLoaded", "consumed", "effective", "pending"):
        state[f"settings.lightGrid.{key}"] = {"type": "boolean", "initial": False}
    for key in ("available", "fallback"):
        state[f"settings.renderer.{key}"] = {"type": "boolean", "initial": False}
    # FPS-05: the count the scene draws with while it is below the applied MSAA.
    state["settings.msaa.clamped"] = {"type": "boolean", "initial": False}
    state["settings.msaa.status"] = {"type": "string", "initial": "#str_231772"}
    state.update(system_display_catalog.keys())
    render = {"catalog": "string", "count": "number", "selected": "number", "active": "string", "pending": "boolean",
              "autoDetect": "boolean", "canRestart": "boolean", "canChoose": "boolean", "vulkan": "boolean", "gl": "boolean",
              "gles": "boolean", "notice": "string", "backend": "string"}
    for index in range(RENDER_SLOTS):
        render[f"{index}.label"], render[f"{index}.usable"] = "string", "boolean"
    for key, kind in render.items():
        initial = {"string": "", "boolean": False, "number": -1 if key == "selected" else 0}[kind]
        state[f"settings.render.{key}"] = {"type": kind, "initial": initial}
    return state


def page_actions(doc: Document) -> None:
    for key in EDITS:
        kind = CATALOG[key][0]
        doc.actions[f"edit.{key}"] = {"input": kind, "operation": "settings.system.edit", "arguments": {key: {"input": "value"}}}
    request = {"request": st("settings.request")}
    doc.actions.update({
        "begin": {"operation": "settings.system.begin", "arguments": {}},
        "apply": {"operation": "settings.system.apply", "arguments": {}},
        "cancel": {"operation": "settings.system.cancel", "arguments": {}},
        "defaults": {"operation": "settings.system.defaults", "arguments": {}},
        "discard": {"operation": "settings.system.revert", "arguments": {}},
        "keep": {"operation": "settings.system.confirm", "arguments": dict(request)},
        "revert": {"operation": "settings.system.revert", "arguments": dict(request)},
        "retry": {"operation": "settings.system.retry", "arguments": dict(request)},
        "dismiss": {"operation": "ui.dismiss", "arguments": {}},
        # The Enable rows show the inverse of the stock skip settings.
        **{f"edit.{key}-enabled": {"input": "boolean", "operation": "settings.system.edit",
                                   "arguments": {key: no({"input": "value"})}} for key in ("r_skipSpecular", "r_skipBump", "r_skipSky")},
        "edit.ambient-enabled": {"input": "boolean", "operation": "settings.system.edit",
                                 "arguments": {"r_forceAmbient": op("select", {"input": "value"}, 0.7, 0)}},
        # V-Sync and Expand Across Displays are check boxes over CVars of 0 or 1.
        **{f"edit.{key}-on": {"input": "boolean", "operation": "settings.system.edit",
                              "arguments": {key: op("select", {"input": "value"}, 1, 0)}} for key in ("r_swapInterval", "r_multiScreen")},
        # Ambient Occlusion: 0 Off, else r_ssaoMethod + 1 (SSAO, HBAO, GTAO). Off
        # keeps the method, so turning it back on restores the choice.
        # Window Mode: 0 Windowed, 1 Borderless, 2 Fullscreen (the desktop's
        # size), 3 Exclusive Fullscreen. A window keeps the fullscreen policy
        # and fullscreen keeps the borderless switch, so a change edits only
        # what the chosen mode means.
        "edit.window-mode": {"input": "number", "operation": "settings.system.edit",
                             "arguments": {"r_fullscreen": op(">=", {"input": "value"}, 2),
                                           "r_borderless": op("select", op("<", {"input": "value"}, 2),
                                                              op("==", {"input": "value"}, 1), st("settings.draft.r_borderless")),
                                           "r_fullscreenDesktop": op("select", op(">=", {"input": "value"}, 2),
                                                                     op("==", {"input": "value"}, 2),
                                                                     st("settings.draft.r_fullscreenDesktop"))}},
        "edit.ambient-occlusion": {"input": "number", "operation": "settings.system.edit",
                                   "arguments": {"r_ssao": op(">", {"input": "value"}, 0),
                                                 "r_ssaoMethod": op("select", op(">", {"input": "value"}, 0),
                                                                    op("-", {"input": "value"}, 1),
                                                                    st("settings.draft.r_ssaoMethod"))}},
        # Shadows: a level of the presets' shadow ladder, its whole recipe.
        "edit.shadow-quality": {"input": "number", "operation": "settings.system.edit", "arguments": shadow_patch({"input": "value"})},
        # A row back to its preset's value, and every row a preset fills.
        **{f"reset.{ident}": {"operation": "settings.system.edit", "arguments": patch} for ident, (_changed, patch) in preset_rows().items()},
        "reset.settings_preset": {"operation": "settings.system.edit",
                                  "arguments": {key: value for _changed, patch in preset_rows().values() for key, value in patch.items()}},
        "applyExit": {"operation": "settings.system.applyExit", "arguments": {}},
        "focusNumberDraft": {"operation": "ui.numberDrafts.focus", "arguments": {}},
        "preset": {"input": "string", "operation": "settings.system.preset", "arguments": {"name": {"input": "value"}}},
        "autoDetect": {"operation": "settings.system.autodetect", "arguments": {}},
        "resetSizes": {"operation": "settings.system.edit", "arguments": {"ui_retainedScale": 1, "ui_retainedTextScale": 1}},
        # A custom size selects the custom resolution (r_mode -1), as the
        # stock entry did.
        **{f"size.{key}": {"input": "number", "operation": "settings.system.edit", "arguments": {key: {"input": "value"}, "r_mode": -1}}
           for key in ("r_customWidth", "r_customHeight")},
        **{f"display.{name}": {"input": "number", "operation": f"settings.system.{operation}",
                               "arguments": {"index": {"input": "value"}, "catalog": st("settings.display.catalog")}}
           for name, operation in (("select", "display"), ("mode", "displayMode"), ("refresh", "displayRefresh"))},
        "render.backend": {"input": "string", "operation": "settings.system.backend", "arguments": {"api": {"input": "value"}}},
        "render.device": {"input": "number", "operation": "settings.system.renderDevice",
                          "arguments": {"index": {"input": "value"}, "catalog": st("settings.render.catalog")}},
        "restartRenderer": {"operation": "settings.system.restartRenderer", "arguments": {}},
    })


def page_events(doc: Document) -> None:
    """The draft's programs: Back asks before it drops a draft, the Menu
    button applies one, and each button acts only while it can."""
    when = lambda condition, *steps: [{"op": "if", "condition": condition, "then": list(steps)}]
    action = lambda name: {"op": "action", "action": name}
    call = lambda name: {"op": "call", "event": name}
    discard_hidden = {"op": "setState", "values": {"page.discardVisible": False}}
    doc.events.update({
        "onBack": [{"op": "if", "condition": st("page.discardVisible"), "then": [call("continueEditing")], "else": [
            {"op": "if", "condition": op("&&", no(st("settings.busy")), op("||", op("==", st("settings.phase"), 0),
                                                                          op("==", st("settings.phase"), 1))),
             "then": [{"op": "if", "condition": op("||", st("settings.dirty"), st("ui.numberDraftsPending")),
                       "then": [{"op": "setState", "values": {"page.discardVisible": True}}], "else": [action("dismiss")]}]}]}],
        "onMenuButton": [{"op": "if", "condition": st("settings.confirmationVisible"), "then": [call("confirmationBack")], "else": [
            {"op": "if", "condition": st("page.discardVisible"), "then": [call("continueEditing")], "else": [
                {"op": "if", "condition": st("ui.numberDraftsPending"), "then": [action("focusNumberDraft")], "else": [
                    {"op": "if", "condition": st("settings.dirty"), "then": [call("apply")], "else": [call("onBack")]}]}]}]}],
        "discard": when(DISCARD_LIVE, action("cancel"), discard_hidden, action("dismiss")),
        "continueEditing": [discard_hidden, action("focusNumberDraft")],
        "applyExit": when(APPLY_EXIT, discard_hidden, action("applyExit")),
        "confirmationBack": when(st("settings.canRevert"), action("revert")),
        "apply": when(CAN_APPLY, action("apply")),
        "autoDetect": when(both(QUIET, st("settings.render.autoDetect")), action("autoDetect")),
        "resetSizes": when(QUIET, action("resetSizes")),
        "restartRenderer": when(both(QUIET, st("settings.render.canRestart")), action("restartRenderer")),
    })


def gate(doc: Document, ident: str, enabled: dict, low: float | None = 0.4, opacity: dict | None = None) -> None:
    doc.bind(f"{ident}.enabled", ident, "enabled", enabled)
    if opacity is not None:
        doc.bind(f"{ident}.opacity", ident, "opacity", opacity)
    elif low is not None:
        doc.bind(f"{ident}.opacity", ident, "opacity", dim(enabled, low))


def row(doc: Document, ident: str, label_key: str, kind: str, value_x: float, width: float | None = None, **more) -> dict:
    """A section 7 setting row on the stock pitch whose list unfolds within
    the pages."""
    return value_row(doc, ident, label_key, kind, U * (width or COLUMN_W), value_x, row_h=U * ROW_PITCH, placement=BODY, wrap=True,
                     **more)


def choice(doc: Document, ident: str, label_key: str, value_x: float, action: str, value: dict, entries: list, **more) -> dict:
    return row(doc, ident, label_key, "choice", value_x, value=value, action=action, entries=entries, **more)


MARKED: list = []                         # the rows that carry a reset mark, for their edges
TOUCH_MARKS = False                       # the touch document's marks: a strip under the row (retained_touch)
TOUCH_PAIR_PLAIN = False                  # the touch document's sliders: full-width slider without cramped numeric text field


def preset_mark(doc: Document, row_node: dict, changed: dict) -> dict:
    """A row a preset fills, with its reset mark: while `changed` (the draft
    no longer holds the preset's value) a return arrow stands in the margin
    between the focus rail and the label, a small button that runs the row's
    reset and hands the focus back to the row (the mark goes as it acts).
    The mark follows its row in the reading order, so Down reaches it (a
    mark not shown is passed over), and Right returns from it to its row."""
    ident, row_h = row_node["id"], U * ROW_PITCH
    button = f"{ident}_reset"
    whole = [(0, 0), ({"fraction": 1}, 0), ({"fraction": 1}, {"fraction": 1}), (0, {"fraction": 1})]
    arrow = vector(f"{button}-arrow", {**absolute(left=2, top=(row_h - 12) / 2, width=12, height=12), "opacity": number(0.85),
                                       "pointer-events": keyword("none")}, [
        path("head", [(0, 4), (4, 0), (4, 8)], fill=solid(rgb(ORANGE))),
        path("tail", [(4, 4), (9, 4), (11, 6), (11, 9), (9, 11), (3, 11)], closed=False, stroke=stroke(solid(rgb(ORANGE)), 1.5))])
    focus = vector(f"{button}-focus", {**absolute(left=0, top=(row_h - 16) / 2, width=16, height=16), "opacity": number(0),
                                       "pointer-events": keyword("none")},
                   [path("focus", whole, fill=solid(rgb(ORANGE, 0.18)), stroke=stroke(solid(rgb(ORANGE)), 1))])
    states = doc.states(button, {state: [(f"{button}-arrow", "opacity", number(ink)), (f"{button}-focus", "opacity", number(ring))]
                                 for state, ink, ring in (("default", 0.85, 0), ("hover", 1, 0.55), ("focus", 1, 1), ("pressed", 1, 1),
                                                          ("disabled", 0.85, 0))})
    mark = group(button, {**absolute(left=6, top=0, width=16, height=row_h), "display": keyword("none"), "opacity": number(1)},
                 [focus, arrow], control={"role": "button", "label": "#str_233302", "event": f"reset.{ident}", "states": states,
                                          "navigation": {"left": button, "right": ident}})
    doc.events[f"reset.{ident}"] = [{"op": "if", "condition": both(EDITABLE, changed),
                                     "then": [{"op": "action", "action": f"reset.{ident}"}, {"op": "focus", "control": ident}]}]
    MARKED.append(row_node)
    doc.bind(f"{button}.display", button, "display", op("select", changed, "block", "none"))
    gate(doc, button, both(EDITABLE, changed), None)
    if TOUCH_MARKS:
        # A finger's strip under the row, the row's width, the arrow and its
        # name ("Reset to Preset") on it.
        strip_h = 44.0
        arrow["properties"].update(absolute(left=21, top=(strip_h - 12) / 2, width=12, height=12))
        focus["properties"].update(absolute(left=0, top=0))
        focus["properties"].update({"width": length(100, "%"), "height": length(100, "%")})
        caption = label(f"{button}-label", "#str_233302", {**absolute(left=41, top=0, right=8, height=strip_h),
                        **typeface("lowpixel", 15, strip_h, rgb(ORANGE)), "white-space": keyword("nowrap"),
                        "overflow": keyword("hidden"), "text-overflow": keyword("ellipsis"), "pointer-events": keyword("none")})
        mark["properties"] = {"position": keyword("relative"), "display": keyword("none"), "width": length(U * COLUMN_W),
                              "height": length(strip_h), "opacity": number(1)}
        mark["children"].append(caption)
        return group(f"{ident}_marked", {"position": keyword("relative"), "display": keyword("block"), "width": length(U * COLUMN_W),
                                         "flex-shrink": number(0)}, [row_node, mark])
    return group(f"{ident}_marked", {"position": keyword("relative"), "display": keyword("block"), "width": length(U * COLUMN_W),
                                     "height": length(row_h), "flex-shrink": number(0)}, [row_node, mark])


def device_list(row_node: dict, entries: list) -> dict:
    """A list of device names, which run long ("NVIDIA GeForce RTX 4060
    Laptop GPU"): the closed value takes two lines, and the list unfolds
    across the whole row."""
    ident, row_h = row_node["id"], U * ROW_PITCH
    children = row_node["children"]
    value = next(child for child in children if child["id"] == f"{ident}-value")
    box = {key: value["properties"][key] for key in ("position", "left", "top", "width", "right", "height") if key in value["properties"]}
    value["properties"] = {"text": value["properties"]["text"], "position": keyword("relative"), "display": keyword("block"),
                           "width": value["properties"].get("width", length(100, "%")),
                           "max-height": length(row_h - 2), **typeface("lowpixel", 14, 16, rgb(VALUE)), "white-space": keyword("normal"),
                           "word-break": keyword("break-word"), "overflow": keyword("hidden")}
    children[children.index(value)] = group(f"{ident}-value-box", {**box, "display": keyword("flex"), "align-items": keyword("center"),
                                                                   "pointer-events": keyword("none")}, [value])
    popup, options = choice_popup(ident, entries, U * COLUMN_W - 16)
    popup["properties"]["left"] = length(8)
    popup["properties"]["top"] = length(row_h)
    old = next(child for child in children if child["id"] == f"{ident}-popup")
    children[children.index(old)] = popup
    row_node["control"]["options"] = options
    return row_node


def listed(key: str, values: tuple, first: int = 0) -> list:
    """Options labelled from one stock list, `first` its index for the first."""
    return [((key, first + index), value) for index, value in enumerate(values)]


def note(ident: str, key: str, lines: int = 2, tint: list | None = None) -> dict:
    """Up to `lines` lines of text among a column's rows, under the label
    column, two to a row's slot: a row's status or help, or a hint."""
    face, size, base = NOTE_FACE
    height = U * ROW_PITCH * math.ceil(lines * NOTE_LINE / (U * ROW_PITCH))
    return label(ident, key, {"position": keyword("relative"), "display": keyword("block"), "width": length(NOTE_W),
                              "height": length(height), "margin-left": length(21), "padding-top": length(2), "flex-shrink": number(0),
                              **typeface(face, size, NOTE_LINE, tint or base), "white-space": keyword("normal"),
                              "overflow": keyword("hidden"), "pointer-events": keyword("none")})


def number_field(doc: Document, ident: str, label_key: str, action: str, value: dict, minimum: float, maximum: float, *,
                 left: float, width: float, row_h: float, integer: bool, decimal_places: bool,
                 states: dict | None = None) -> dict:
    """A typed number (the adapter's number draft): its field in the row's
    value column, Enter committing the text to `action`. The adapter shows
    the validation under the row while the text cannot be taken."""
    field_h = 22.0
    whole = [(0, 0), ({"fraction": 1}, 0), ({"fraction": 1}, {"fraction": 1}), (0, {"fraction": 1})]
    ink = lambda name, tint, w, h: vector(name, {**absolute(left=0, top=0, width=w, height=h), "display": keyword("block"),
                                                 "opacity": number(1), "pointer-events": keyword("none")},
                                          [path("ink", whole, fill=solid(tint))])
    parts = {part: f"{ident}-{part}" for part in ("viewport", "text", "selection", "caret", "composition", "validation")}
    plate = vector(f"{ident}-field", {**absolute(left=left, top=(row_h - field_h) / 2, width=width, height=field_h),
                                      "pointer-events": keyword("none")},
                   [path("field", whole, fill=solid([0, 0, 0, 0.6]), stroke=stroke(solid(rgb(OLIVE, 0.45)), 1))])
    focus = vector(f"{ident}-field-focus", {**absolute(left=left, top=(row_h - field_h) / 2, width=width, height=field_h),
                                            "opacity": number(0), "pointer-events": keyword("none")},
                   [path("focus", whole, stroke=stroke(solid(rgb(ORANGE)), 1.5))])
    text = label(parts["text"], PLACEHOLDER, {**absolute(left=6, top=0, width=4096, height=field_h),
                 **typeface("lowpixel", 15, field_h, rgb(VALUE)), "white-space": keyword("pre"), "text-align": keyword("left")})
    viewport = group(parts["viewport"], {**absolute(left=left, top=(row_h - field_h) / 2, width=width, height=field_h),
                                         "display": keyword("block"), "overflow": keyword("hidden")},
                     [ink(parts["selection"], rgb(ORANGE, 0.4), 0, field_h), text,
                      ink(parts["caret"], [1, 1, 1, 1], 1, field_h), ink(parts["composition"], rgb(ORANGE), 0, 1)])
    validation = label(parts["validation"], PLACEHOLDER, {**absolute(left=21, top=row_h + 1, width=U * COLUMN_W - 33, height=16),
                       **typeface("lowpixel", 13, 16, ERROR_TINT), "white-space": keyword("nowrap"), "overflow": keyword("hidden"),
                       "display": keyword("none"), "pointer-events": keyword("none")})
    if states is None:
        states = doc.states(ident, {state: [(f"{ident}-field-focus", "opacity", number(level))] for state, level in (
            ("default", 0), ("hover", 0.55), ("focus", 1), ("pressed", 1), ("disabled", 0))})
    control = {"role": "number", "label": label_key, "action": action, "value": value, "minimum": minimum, "maximum": maximum,
               "exponent": decimal_places, "maxBytes": 128 if decimal_places else 32, "parts": parts, "states": states}
    if integer:
        control["integer"] = True
    return {"plate": plate, "focus": focus, "viewport": viewport, "validation": validation, "control": control}


def size_row(doc: Document, ident: str, label_key: str, value_x: float, action: str, setting: str, minimum: int) -> dict:
    """A window or custom size: a whole number of pixels, typed, the row
    itself the field, its rail and wash answering the field's focus."""
    row_h = U * ROW_PITCH
    caption = label(f"{ident}-label", label_key, {"position": keyword("relative"), "display": keyword("block"), "flex-shrink": number(1),
                    "min-width": length(0), **row_face(True, row_h), "overflow": keyword("hidden")})
    head = group(f"{ident}-head", {**absolute(left=21, top=0, width=value_x - 29, height=row_h), "display": keyword("flex"),
                                   "flex-direction": keyword("row"), "align-items": keyword("center")}, [caption])
    field = number_field(doc, ident, label_key, action, {"state": f"settings.draft.{setting}"}, minimum, 16384, left=value_x - 8,
                         width=90, row_h=row_h, integer=True, decimal_places=False, states=row_states(doc, ident))
    return group(ident, {"position": keyword("relative"), "display": keyword("block"), "width": length(U * COLUMN_W),
                         "height": length(row_h), "opacity": number(1), "flex-shrink": number(0)},
                 [*row_chrome(ident, row_h), head, field["plate"], field["viewport"], field["validation"]], control=field["control"])


def slider_pair(doc: Document, ident: str, label_key: str, value_x: float, setting: str, minimum: float, maximum: float, step: float,
                decimals: int) -> dict:
    """A slider with its typed number after it in one row: the slider moves
    in steps, the number takes any value in range, both into one draft."""
    row_h, value = U * ROW_PITCH, {"state": f"settings.draft.{setting}"}
    action = f"edit.{setting}"
    if TOUCH_PAIR_PLAIN:
        return value_row(doc, ident, label_key, "slider", U * COLUMN_W, value_x, value=value, action=action,
                         slider=(minimum, maximum, step, decimals), row_h=row_h, placement=BODY, wrap=True)
    slider_w = U * COLUMN_W - NUMBER_W - 6
    slider = value_row(doc, ident, label_key, "slider", slider_w, value_x, value=value, action=action,
                       slider=(minimum, maximum, step, decimals), row_h=row_h, placement=BODY, wrap=True)
    slider["properties"].update(absolute(left=0, top=0))
    for child in slider["children"]:
        if child["id"] == f"{ident}-value":
            child["properties"]["display"] = keyword("none")
    # The track takes the readout's room: the number field shows the value.
    track_node = next(child for child in slider["children"] if child["id"] == f"{ident}-track")
    track_node["properties"]["width"] = length(track_node["properties"]["width"]["value"] + 48)
    paired = f"{ident}_number"
    field = number_field(doc, paired, label_key, action, value, minimum, maximum, left=0, width=NUMBER_W, row_h=row_h, integer=False,
                         decimal_places=True)
    number_control = group(paired, {**absolute(left=0, top=0, width=NUMBER_W, height=row_h), "opacity": number(1)},
                           [field["plate"], field["focus"], field["viewport"], field["validation"]], control=field["control"])
    field["validation"]["properties"]["left"] = length(-(slider_w + 6) + 21)
    controls = group(f"{ident}_row-controls", absolute(left=slider_w + 6, top=0, width=NUMBER_W, height=row_h), [number_control])
    return group(f"{ident}_row", {"position": keyword("relative"), "display": keyword("block"), "width": length(U * COLUMN_W),
                                  "height": length(row_h), "flex-shrink": number(0)}, [slider, controls])


def dialog_button(doc: Document, ident: str, key: str, width: float = 8, **command) -> dict:
    """A dialog's action: the stock popup's cut plate with an orange focus
    outline, `width` em wide where the row has room, growing with its label."""
    cut = [(6, 0), ({"fraction": 1, "dp": -6}, 0), ({"fraction": 1}, 6), ({"fraction": 1}, {"fraction": 1, "dp": -6}),
           ({"fraction": 1, "dp": -6}, {"fraction": 1}), (0, {"fraction": 1}), (0, 6)]
    plate = vector(f"{ident}-plate", {**absolute(left=0, top=0), "width": length(100, "%"), "height": length(100, "%"),
                                      "pointer-events": keyword("none")},
                   [path("field", cut, fill=solid([0.035, 0.047, 0.031, 0.96]), stroke=stroke(solid(rgb(OLIVE, 0.6)), 1))])
    focus = vector(f"{ident}-focus", {**absolute(left=0, top=0), "width": length(100, "%"), "height": length(100, "%"),
                                      "opacity": number(0.12), "pointer-events": keyword("none")},
                   [path("focus", cut, stroke=stroke(solid(rgb(ORANGE)), 2))])
    caption = label(f"{ident}-label", key, {"position": keyword("relative"), "display": keyword("block"),
                                            **typeface("marine", 16, 23, [1, 1, 1, 0.88]), "white-space": keyword("normal"),
                                            "text-align": keyword("center"), "word-break": keyword("normal")})
    states = doc.states(ident, {state: [(f"{ident}-focus", "opacity", number(level))] for state, level in (
        ("default", 0.12), ("hover", 0.55), ("focus", 1), ("pressed", 0.8), ("disabled", 0.025))})
    return group(ident, {"position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("column"),
                         "justify-content": keyword("center"), "box-sizing": keyword("border-box"), "opacity": number(1),
                         "min-width": length(0),
                         "min-height": length(44), "flex-grow": number(1), "padding": length(10), "width": length(width, "em"),
                         "max-width": length(100, "%")}, [plate, focus, caption],
                 control={"role": "button", "label": key, **command, "states": states})


def body_scrollbar(doc: Document, ident: str, viewport: str, label_key: str) -> dict:
    """A dialog body's scrollbar, for text sizes that outgrow the dialog."""
    trough = [(16, 0), (22, 0), (22, {"fraction": 1}), (14, {"fraction": 1}), (14, 2)]
    thumb = [(14, 0), (26, 0), (26, {"fraction": 1, "dp": -4}), (22, {"fraction": 1}), (10, {"fraction": 1}), (10, 4)]
    whole = {**absolute(left=0, top=0), "width": length(100, "%"), "height": length(100, "%"), "pointer-events": keyword("none")}
    states = doc.states(ident, {state: [(f"{ident}-thumb-active", "opacity", number(level))] for state, level in (
        ("default", 0), ("hover", 0.55), ("focus", 0.85), ("pressed", 1), ("disabled", 0))})
    return group(ident, {"position": keyword("relative"), "display": keyword("block"), "width": length(36), "min-width": length(36),
                         "flex-grow": number(0), "flex-shrink": number(0), "opacity": number(1)}, [
        group(f"{ident}-track", {"position": keyword("relative"), "display": keyword("block"), "width": length(36),
                                 "height": length(100, "%"), "opacity": number(1)}, [
            vector(f"{ident}-trough", {**whole, "opacity": number(1)}, [
                path("outline", trough, fill=solid([0.0353, 0.0471, 0.0314, 0.95]), stroke=stroke(solid(rgb(OLIVE, 0.4)), 1))]),
            group(f"{ident}-thumb", {**absolute(left=0, top=0, width=36, height=36), "opacity": number(1)}, [
                vector(f"{ident}-thumb-base", {**whole, "opacity": number(1)}, [
                    path("outline", thumb, fill=solid([0.32, 0.36, 0.16, 0.95]), stroke=stroke(solid(rgb(OLIVE)), 1))]),
                vector(f"{ident}-thumb-active", {**whole, "opacity": number(0)}, [
                    path("outline", thumb, fill=solid(rgb(ORANGE)), stroke=stroke(solid(rgb(ORANGE)), 1))]),
            ]),
        ]),
    ], control={"role": "scrollbar", "label": label_key, "viewport": viewport, "orientation": "vertical", "lineStep": 36,
                "minimumThumb": 36, "parts": {"track": f"{ident}-track", "thumb": f"{ident}-thumb"}, "states": states})


def dialog(doc: Document, prefix: str, title_key: str, texts: list, buttons: list, shown: dict, focus: str, back: str) -> dict:
    """A section 6 dialog over the page while `shown`: the soft focus (or,
    with soft focus off, the 0.6 scrim) behind a cut plate 35 em wide at
    most, its title and text in a body that scrolls when a large text size
    outgrows the screen, and its actions in a row that wraps. It holds the
    input while it shows: `focus` takes the focus and Back runs `back`."""
    whole = {**absolute(left=0, top=0), "width": length(100, "%"), "height": length(100, "%"), "pointer-events": keyword("none")}
    cut = [(12, 0), ({"fraction": 1, "dp": -12}, 0), ({"fraction": 1}, 12), ({"fraction": 1}, {"fraction": 1, "dp": -12}),
           ({"fraction": 1, "dp": -12}, {"fraction": 1}), (0, {"fraction": 1}), (0, 12)]
    title = label(f"{prefix}-panel-title", title_key, {"position": keyword("relative"), "display": keyword("block"),
                  **typeface("marine", 22, 28, [1, 1, 1, 0.88]), "white-space": keyword("normal"), "margin-bottom": length(12)})
    body = group(f"{prefix}-body", {"position": keyword("relative"), "display": keyword("block"), "width": length(0),
                                    "min-width": length(0), "min-height": length(0), "flex-grow": number(1),
                                    "overflow": keyword("auto")}, [title, *texts])
    region = group(f"{prefix}-scroll-region", {"position": keyword("relative"), "display": keyword("flex"), "width": length(100, "%"),
                                               "min-height": length(0), "flex-shrink": number(1), "overflow": keyword("hidden"),
                                               "column-gap": length(8), "align-items": keyword("stretch"), "margin-bottom": length(12)},
                   [body, body_scrollbar(doc, f"{prefix}_body_scrollbar", f"{prefix}-body", title_key)])
    actions = group(f"{prefix}-actions", {"position": keyword("relative"), "display": keyword("flex"), "opacity": number(1),
                                          "flex-wrap": keyword("wrap"), "row-gap": length(8), "column-gap": length(8),
                                          "flex-shrink": number(0)}, buttons)
    # Border-box sizing keeps the padded plate (and panel) within 100 %.
    plate = vector(f"{prefix}-panel-plate", {"position": keyword("relative"), "display": keyword("flex"), "opacity": number(1),
                                             "box-sizing": keyword("border-box"),
                                             "width": length(DIALOG_W, "em"), "max-width": length(100, "%"), "padding": length(16),
                                             "flex-direction": keyword("column"), "max-height": length(100, "%")},
                   # The pop-up's opaque black frame (user rule, 5 November
                   # 2026), beneath the plate: the fill covers its inner half, so
                   # 2 dp of black shows outside the olive outline.
                   [path("rim", cut, stroke=stroke(solid([0, 0, 0, 1]), 4)),
                    path("dialog", cut, fill=solid([0.035, 0.047, 0.031, 1]), stroke=stroke(solid(rgb(OLIVE, 0.7)), 1))],
                   [region, actions])
    soft = group(f"{prefix}-panel-softfocus", {**whole, "display": keyword("none"), "backdrop-blur": length(7.5),
                                               "backdrop-saturate": number(0.8)})
    scrim = group(f"{prefix}-panel-scrim", {**whole, "display": keyword("block"), "background-color": colour([0, 0, 0, 0.6])})
    for node, on in ((f"{prefix}-panel-softfocus", "block"), (f"{prefix}-panel-scrim", "none")):
        doc.bind(f"{node}.display", node, "display", op("select", st("soft_focus"), on, "block" if on == "none" else "none"))
    doc.bind(f"{prefix}-panel.display", f"{prefix}-panel", "display", op("select", shown, "flex", "none"))
    return group(f"{prefix}-panel", {**absolute(left=0, top=0), "width": length(100, "%"), "height": length(100, "%"),
                                     "display": keyword("none"), "box-sizing": keyword("border-box"), "padding": length(16), "align-items": keyword("center"),
                                     "justify-content": keyword("center")}, [soft, scrim, plate],
                 modal={"initialFocus": focus, "back": back})


def dialogs(doc: Document) -> list:
    """Keep or Revert after a display change, and the unapplied draft's
    question on the way out."""
    keep = dialog_button(doc, "settings_keep", "#str_229994", action="keep")
    revert = dialog_button(doc, "settings_revert", "#str_229995", action="revert")
    retry = dialog_button(doc, "settings_retry", "#str_229996", action="retry")
    for ident, state in (("settings_keep", "settings.canConfirm"), ("settings_revert", "settings.canRevert"),
                         ("settings_retry", "settings.canRetry")):
        gate(doc, ident, st(state))
    for ident, state in (("settings_keep", "settings.canConfirm"), ("settings_retry", "settings.canRetry")):
        doc.bind(f"{ident}.display", ident, "display", op("select", st(state), "flex", "none"))
    text = lambda ident, key, size, line, tint, gap, more=None: label(ident, key, {
        "position": keyword("relative"), "display": keyword("block"), **typeface("marine", size, line, tint),
        "white-space": keyword("normal"), "margin-bottom": length(gap), **(more or {})})
    message = text("confirmation-message", "#str_230013", 16, 23, [1, 1, 1, 0.88], 8, {"min-height": length(48)})
    countdown = text("confirmation-countdown", "#str_230007", 28, 34, rgb(ORANGE), 0)
    doc.bind("confirmation-panel-title.text", "confirmation-panel-title", "text",
             op("select", op("==", st("settings.phase"), 3), "#str_230077", "#str_229993"))
    doc.bind("confirmation-message.text", "confirmation-message", "text", st("settings.message"))
    doc.bind("confirmation-countdown.text", "confirmation-countdown", "text",
             {"op": "numberText", "args": [op("ceil", st("settings.remaining"))], "decimals": 0})
    # The Keep countdown only means something while Keep is offered; during
    # recovery it would read 0 under "Settings need attention" (#260).
    doc.bind("confirmation-countdown.display", "confirmation-countdown", "display",
             op("select", st("settings.canConfirm"), "block", "none"))
    confirm = dialog(doc, "confirmation", "#str_229993", [message, countdown], [keep, revert, retry], st("settings.confirmationVisible"),
                     "settings_revert", "confirmationBack")

    apply_exit = dialog_button(doc, "discard_apply_changes", "#str_200241", 10, event="applyExit")
    keep_editing = dialog_button(doc, "discard_keep_editing", "#str_229999", 10, event="continueEditing")
    drop = dialog_button(doc, "discard_changes", "#str_41750", 10, event="discard")
    gate(doc, "discard_keep_editing", op("&&", DISCARD_OPEN, EDITING))
    gate(doc, "discard_changes", DISCARD_LIVE)
    gate(doc, "discard_apply_changes", APPLY_EXIT)
    discard = dialog(doc, "discard", "#str_230014", [], [apply_exit, keep_editing, drop], DISCARD_LIVE, "discard_keep_editing",
                     "continueEditing")
    return [confirm, discard]


def hdr_calibration_overlay(doc: Document, hdr_on: dict, hdr_peak_cvar: dict, hdr_paper_cvar: dict,
                            hdr_sdr_curve_cvar: dict, hdr_pattern: dict, touch: bool) -> dict:
    """Dedicated full-screen HDR calibration screen (VK-08, r_hdrOutputCalibration 2).

    Frames three percentage-aligned test wells matching CalibrationScreenNits in
    src/renderer/Vulkan/shaders/hdr_output.frag (Peak Clip, Paper White /
    Mid-Grey / Near-Black Detail, Highlight Headroom & Constant-Hue Colour
    Ramps) above a bottom control dock kept strictly at SDR paper-white levels.
    When HDR output is inactive, SDR preview swatches fill the wells; when HDR
    output is active, the output shader overwrites the interior of the three
    wells with exact linear-nit HDR10/scRGB signals."""
    cut_box = [(10, 0), ({"fraction": 1, "dp": -10}, 0), ({"fraction": 1}, 10), ({"fraction": 1}, {"fraction": 1, "dp": -10}),
               ({"fraction": 1, "dp": -10}, {"fraction": 1}), (0, {"fraction": 1}), (0, 10)]
    cut_dock = [(12, 0), ({"fraction": 1, "dp": -12}, 0), ({"fraction": 1}, 12), ({"fraction": 1}, {"fraction": 1, "dp": -12}),
                ({"fraction": 1, "dp": -12}, {"fraction": 1}), (0, {"fraction": 1}), (0, 12)]

    def pct_box(left: float, top: float, width: float, height: float) -> dict:
        return {"position": keyword("absolute"), "left": length(left, "%"), "top": length(top, "%"),
                "width": length(width, "%"), "height": length(height, "%")}

    def frame_well(ident: str, left: float, top: float, width: float, height: float, preview_paths: list) -> dict:
        return vector(ident, {**pct_box(left, top, width, height), "pointer-events": keyword("none")}, [
            path("rim", cut_box, stroke=stroke(solid([0, 0, 0, 1]), 4)),
            path("well", cut_box, fill=solid([0.02, 0.028, 0.018, 1]), stroke=stroke(solid(rgb(OLIVE, 0.78)), 1.5)),
            *preview_paths,
        ])

    # Chamfered emblem helper inside percentage-based preview wells.
    def emblem_path(ident: str, cx: float, cy: float, rx: float, ry: float, ch: float, fill_col: list) -> dict:
        pts = [
            ({"fraction": cx - rx + ch}, {"fraction": cy - ry}),
            ({"fraction": cx + rx - ch}, {"fraction": cy - ry}),
            ({"fraction": cx + rx}, {"fraction": cy - ry + ch}),
            ({"fraction": cx + rx}, {"fraction": cy + ry - ch}),
            ({"fraction": cx + rx - ch}, {"fraction": cy + ry}),
            ({"fraction": cx - rx + ch}, {"fraction": cy + ry}),
            ({"fraction": cx - rx}, {"fraction": cy + ry - ch}),
            ({"fraction": cx - rx}, {"fraction": cy - ry + ch}),
        ]
        return path(ident, pts, fill=solid(fill_col))

    def rect_path(ident: str, x0: float, y0: float, x1: float, y1: float, fill_spec: dict) -> dict:
        pts = [({"fraction": x0}, {"fraction": y0}), ({"fraction": x1}, {"fraction": y0}),
               ({"fraction": x1}, {"fraction": y1}), ({"fraction": x0}, {"fraction": y1})]
        return path(ident, pts, fill=fill_spec)

    header = group("hdrCalibration-header", {**pct_box(4.6, 1.8, 90.8, 5.8), "display": keyword("flex"),
                                             "flex-direction": keyword("row"), "align-items": keyword("center"),
                                             "pointer-events": keyword("none")}, [
        vector("hdrCalibration-accent", {"position": keyword("relative"), "width": length(8), "height": length(24),
                                         "margin-right": length(10), "flex-shrink": number(0)}, [
            path("bar", [(0, 4), (4, 0), (8, 0), (8, 24), (0, 24)], fill=solid(rgb(ORANGE)))]),
        label("hdrCalibration-title", "#str_234157", {"position": keyword("relative"), "display": keyword("block"),
                                                      **typeface("marine", 22, 26, [1, 1, 1, 0.92]),
                                                      "white-space": keyword("nowrap")}),
    ])
    header_rule = vector("hdrCalibration-rule", {**pct_box(4.6, 7.8, 90.8, 0.4), "pointer-events": keyword("none")}, [
        path("rule", [(0, 0), ({"fraction": 1}, 0)], closed=False, stroke=stroke(solid(rgb(OLIVE, 0.55)), 1.5))])

    cap_style = {**typeface("lowpixel", 12, 16, [1, 1, 1, 0.78]), "white-space": keyword("nowrap"),
                 "overflow": keyword("hidden"), "text-overflow": keyword("ellipsis"), "pointer-events": keyword("none")}
    peak_caption = label("hdrCalibration-peak-caption", "#str_234158", {**pct_box(4.8, 8.6, 42.4, 2.8), **cap_style})
    paper_caption = label("hdrCalibration-paper-caption", "#str_234159", {**pct_box(52.8, 8.6, 42.4, 2.8), **cap_style})
    ramp_caption = label("hdrCalibration-ramp-caption", "#str_234160", {**pct_box(4.8, 46.2, 90.4, 2.8), **cap_style})

    peak_frame = frame_well("hdrCalibration-peak-frame", 4.6, 11.4, 42.8, 32.2, [
        rect_path("peak-field", 0.025, 0.04, 0.975, 0.96, solid([0.96, 0.96, 0.96, 1])),
        emblem_path("peak-emblem", 0.5, 0.5, 0.21, 0.26, 0.08, [0.82, 0.82, 0.82, 1]),
    ])
    paper_frame = frame_well("hdrCalibration-paper-frame", 52.6, 11.4, 42.8, 32.2, [
        rect_path("paper-field", 0.025, 0.04, 0.975, 0.96, solid([0.85, 0.85, 0.85, 1])),
        emblem_path("paper-emblem", 0.5, 0.41, 0.19, 0.22, 0.07, [0.46, 0.46, 0.46, 1]),
        rect_path("shadow-bar", 0.09, 0.75, 0.91, 0.92, solid([0.02, 0.02, 0.02, 1])),
        rect_path("shadow-s1", 0.13, 0.78, 0.34, 0.89, solid([0.09, 0.09, 0.09, 1])),
        rect_path("shadow-s2", 0.39, 0.78, 0.61, 0.89, solid([0.16, 0.16, 0.16, 1])),
        rect_path("shadow-s3", 0.66, 0.78, 0.87, 0.89, solid([0.25, 0.25, 0.25, 1])),
    ])
    ramp_frame = frame_well("hdrCalibration-ramp-frame", 4.6, 49.4, 90.8, 15.2, [
        rect_path("ramp-luma", 0.015, 0.08, 0.985, 0.47,
                  linear((0, 0), ({"fraction": 1}, 0), [(0, [0.02, 0.02, 0.02, 1]), (1, [0.96, 0.96, 0.96, 1])])),
        rect_path("ramp-r", 0.015, 0.54, 0.25, 0.92,
                  linear((0, 0), ({"fraction": 1}, 0), [(0, [0.35, 0.0, 0.0, 1]), (1, [1.0, 0.0, 0.0, 1])])),
        rect_path("ramp-g", 0.26, 0.54, 0.495, 0.92,
                  linear((0, 0), ({"fraction": 1}, 0), [(0, [0.0, 0.35, 0.0, 1]), (1, [0.0, 1.0, 0.0, 1])])),
        rect_path("ramp-b", 0.505, 0.54, 0.74, 0.92,
                  linear((0, 0), ({"fraction": 1}, 0), [(0, [0.0, 0.0, 0.35, 1]), (1, [0.0, 0.0, 1.0, 1])])),
        rect_path("ramp-a", 0.75, 0.54, 0.985, 0.92,
                  linear((0, 0), ({"fraction": 1}, 0), [(0, [0.35, 0.21, 0.0, 1]), (1, [1.0, 0.60, 0.0, 1])])),
    ])

    cal_x = value_column(("#str_233575", "#str_233576", "#str_234161"))
    cal_peak = value_row(doc, "hdr_calibration_peak", "#str_233575", "choice", U * COLUMN_W, cal_x, row_h=U * ROW_PITCH,
                         placement="hdrCalibration-panel", wrap=True, value=hdr_peak_cvar, action="set.r_hdrOutputPeak",
                         entries=listed("#str_233582", HDR_PEAK_LEVELS))
    cal_paper = value_row(doc, "hdr_calibration_paper", "#str_233576", "choice", U * COLUMN_W, cal_x, row_h=U * ROW_PITCH,
                          placement="hdrCalibration-panel", wrap=True, value=hdr_paper_cvar, action="set.r_hdrOutputPaperWhite",
                          entries=listed("#str_233583", HDR_PAPER_LEVELS))
    cal_curve = value_row(doc, "hdr_calibration_sdr_curve", "#str_234161", "choice", U * COLUMN_W, cal_x, row_h=U * ROW_PITCH,
                          placement="hdrCalibration-panel", wrap=True, value=hdr_sdr_curve_cvar, action="set.r_hdrOutputSDRCurve",
                          entries=listed("#str_234162", (0, 1)))

    cal_reset = dialog_button(doc, "hdr_calibration_defaults", "#str_234164", 12, event="hdrCalibrationReset")
    cal_done = dialog_button(doc, "hdr_calibration_done", "#str_234147", 12, event="hdrCalibrationClose")

    controls_col = group("hdrCalibration-controls", {
        "position": keyword("relative"), "display": keyword("flex"), "flex-direction": keyword("column"),
        "row-gap": length(6), "flex-shrink": number(0),
    }, [cal_peak, cal_paper, cal_curve])
    actions_col = group("hdrCalibration-actions", {
        "position": keyword("relative"), "display": keyword("flex"),
        "flex-direction": keyword("row" if touch else "column"),
        "justify-content": keyword("center"), "align-items": keyword("stretch"),
        "row-gap": length(10), "column-gap": length(10),
        "flex-grow": number(1), "min-width": length(0),
        **({} if touch else {"max-width": length(260)}),
    }, [cal_reset, cal_done])
    dock = vector("hdrCalibration-dock", {
        **pct_box(4.6, 66.5, 90.8, 30.8),
        "display": keyword("flex"), "box-sizing": keyword("border-box"),
        "flex-direction": keyword("column" if touch else "row"),
        "flex-wrap": keyword("nowrap" if touch else "wrap"),
        "align-items": keyword("stretch" if touch else "center"),
        "justify-content": keyword("flex-start" if touch else "space-between"),
        "padding": length(14), "column-gap": length(20), "row-gap": length(10),
        "overflow": keyword("auto"),
    }, [
        path("rim", cut_dock, stroke=stroke(solid([0, 0, 0, 1]), 4)),
        path("plate", cut_dock, fill=solid([0.035, 0.047, 0.031, 1]), stroke=stroke(solid(rgb(OLIVE, 0.7)), 1)),
    ], [controls_col, actions_col])

    shown = both(op("==", hdr_pattern, 2), hdr_on, no(st("settings.confirmationVisible")), no(st("page.discardVisible")))
    doc.bind("hdrCalibration-panel.display", "hdrCalibration-panel", "display", op("select", shown, "flex", "none"))
    return group("hdrCalibration-panel", {
        **absolute(left=0, top=0), "width": length(100, "%"), "height": length(100, "%"),
        "display": keyword("none"), "background-color": colour([0.035, 0.047, 0.031, 1]),
    }, [header, header_rule, peak_caption, paper_caption, peak_frame, paper_frame, ramp_caption, ramp_frame, dock],
        modal={"initialFocus": "hdr_calibration_done", "back": "hdrCalibrationClose"})


def check_system_text(notes: list, apply_w: float, message_w: float) -> None:
    """Every shipped language's static notes fit their lines under the label
    column, and APPLY CHANGES its plate."""
    over = {}
    face, size, _tint = NOTE_FACE
    for key, lines in notes:
        for language, text in any_text(key).items():
            parts = text.replace("\\n", "\n").split("\n")
            for part in parts:
                if part.strip() and wrapped_width(part, size, lines - len(parts) + 1) > NOTE_W:
                    over[(key, language)] = round(wrapped_width(part, size, lines - len(parts) + 1))
    for language, text in any_text("#str_200241").items():
        if text_width("marine", text, APPLY_TEXT) > apply_w:
            over[("#str_200241", language)] = round(text_width("marine", text, APPLY_TEXT))
    if over:
        raise SystemExit(f"SYSTEM page text past its room: {over}")
    del message_w


def system_document(touch: bool = False) -> dict:
    doc = Document("openq4.system")
    doc.state.update(page_state())
    page_actions(doc)
    page_events(doc)
    labels = ("#str_229976", "#str_229978", "#str_230141", "#str_230142", "#str_230153", "#str_41091", "#str_230015", "#str_230016",
              "#str_229944", "#str_230017", "#str_229912", "#str_229915", "#str_200147", "#str_229909", "#str_229910", "#str_41093",
              "#str_41092", "#str_229946", "#str_229947", "#str_229975", "#str_229948", "#str_229949", "#str_229945", "#str_200148",
              "#str_233300", "#str_200161", "#str_200162", "#str_223009", "#str_41082", "#str_41088", "#str_41084", "#str_41094",
              "#str_223002", "#str_223003", "#str_41090", "#str_41107", "#str_42820", "#str_41103", "#str_232513", "#str_232548",
              "#str_232550", "#str_232553", "#str_232914", "#str_233574", "#str_233575", "#str_233576", "#str_233577",
              "#str_233587", "#str_233588", "#str_233590", "#str_233591", "#str_233592", "#str_233593", "#str_233595",
              "#str_234117", "#str_234128")
    x = value_column(labels)
    draft = lambda key: st(f"settings.draft.{key}")
    edit = lambda key: f"edit.{key}"

    # GRAPHICS: the preset and the renderer, and the interface's sizes.
    # A preset some row has left reads Custom (an entry that cannot be chosen:
    # the draft still names the preset, which the reset marks return to).
    changed = preset_rows()
    any_changed = changed["settings_msaa"][0]
    for ident in list(changed)[1:]:
        any_changed = op("||", any_changed, changed[ident][0])
    preset = choice(doc, "settings_preset", "#str_229976", x, "preset", op("select", any_changed, "custom", draft("com_performancePreset")),
                    listed("#str_229977", PROFILES) + [("#str_233303", "custom", False)])
    gate(doc, "settings_preset", QUIET, None)
    preset = preset_mark(doc, preset, any_changed)
    autodetect = button_row(doc, "settings_autodetect", "#str_229978", x, None, {"event": "autoDetect"})
    gate(doc, "settings_autodetect", both(QUIET, st("settings.render.autoDetect")))
    backend = choice(doc, "settings_backend", "#str_230141", x, "render.backend", st("settings.render.backend"),
                     [(("#str_230143", 0), "best", True), (("#str_230143", 1), "gl", st("settings.render.gl")),
                      (("#str_230143", 2), "vulkan", st("settings.render.vulkan")), (("#str_230143", 3), "gles", st("settings.render.gles"))])
    gate(doc, "settings_backend", QUIET)
    devices = [("#str_230144", -1)] + [(st(f"settings.render.{index}.label"), index, st(f"settings.render.{index}.usable"))
                                         for index in range(RENDER_SLOTS)] + [("#str_230154", RENDER_SLOTS, False)]
    gpu = device_list(choice(doc, "settings_gpu", "#str_230142", x, "render.device", st("settings.render.selected"), devices,
                             count=op("+", st("settings.render.count"), 1)), devices)
    gate(doc, "settings_gpu", both(QUIET, st("settings.render.canChoose")))
    restart = button_row(doc, "settings_restart_renderer", "#str_230153", x, None,
                         {"event": "restartRenderer"})
    gate(doc, "settings_restart_renderer", both(QUIET, st("settings.render.canRestart")))
    doc.bind("settings_restart_renderer.display", "settings_restart_renderer", "display",
             op("select", st("settings.render.pending"), "block", "none"))
    scale = choice(doc, "settings_resolution_scale", "#str_41091", x, edit("r_screenFraction"), draft("r_screenFraction"),
                   listed("#str_229998", (10, 25, 50, 75, 85, 100, 125, 150, 200)))
    gate(doc, "settings_resolution_scale", EDITABLE)
    active = note("rendering-active", "#str_230152")
    doc.bind("rendering-active.text", "rendering-active", "text", st("settings.render.active"))
    notice = note("rendering-notice", "#str_230145", 3)
    doc.bind("rendering-notice.text", "rendering-notice", "text", st("settings.render.notice"))
    ui_scale = choice(doc, "settings_ui_scale", "#str_230015", x, edit("ui_retainedScale"), draft("ui_retainedScale"),
                      [(("#str_229998", index), value) for index, value in ((3, 0.75), (5, 1), (6, 1.25), (7, 1.5), (8, 2))])
    gate(doc, "settings_ui_scale", QUIET, None)
    text_scale = choice(doc, "settings_text_scale", "#str_230016", x, edit("ui_retainedTextScale"), draft("ui_retainedTextScale"),
                        [(("#str_229998", index), value) for index, value in ((5, 1), (6, 1.25), (7, 1.5), (8, 2))])
    gate(doc, "settings_text_scale", QUIET, None)
    aspect = row(doc, "settings_ui_aspect", "#str_229944", "toggle", x, value=draft("ui_aspectCorrection"), action=edit("ui_aspectCorrection"))
    gate(doc, "settings_ui_aspect", EDITABLE)
    reset = button_row(doc, "settings_reset_sizes", "#str_230017", x, None, {"event": "resetSizes"})
    gate(doc, "settings_reset_sizes", QUIET, None)
    fit = note("interface-fit-note", "#str_230019")

    # SCREEN: the display and its sizes.
    # Phones and tablets run OS-managed fullscreen with no windowed mode,
    # multi-monitor span, or custom resolution sizing (docs/dev/ui/interface-variants.md).
    mobile = device_is(doc, "phone", "tablet")
    not_mobile = no(mobile)
    displays = [(("#str_229914", 0), -1)] + [(st(f"settings.display.{index}.label"), index, op("<", index, st("settings.display.count")))
                                             for index in range(system_display_catalog.DEVICE_SLOTS)]
    device = device_list(choice(doc, "settings_display_device", "#str_229912", x, "display.select", draft("r_screen"), displays,
                                count=st("settings.display.optionCount")), displays)
    gate(doc, "settings_display_device", both(QUIET, st("settings.display.available")), None)
    doc.bind("settings_display_device.display", "settings_display_device", "display", op("select", op("&&", not_mobile, op(
        "&&", st("settings.display.available"), op(
            "||", op("||", op(">", st("settings.display.count"), 1), op(">=", draft("r_screen"), st("settings.display.count"))),
            op("!=", draft("r_screen"), st("settings.baseline.r_screen"))))), "block", "none"))
    # A check box: turning it on waits for a mode that can span (SPAN_ALLOWED,
    # the status note under it says why); one that is on can always go off.
    spanning = op("!=", draft("r_multiScreen"), 0)
    span = row(doc, "settings_multiscreen", "#str_229915", "toggle", x, value=spanning, action="edit.r_multiScreen-on")
    span_offered = op("||", SPAN_ALLOWED, spanning)
    gate(doc, "settings_multiscreen", both(QUIET, st("settings.display.available"), span_offered), opacity=dim(span_offered, 0.45))
    span_shown = op("&&", not_mobile, op("&&", st("settings.display.available"), op(
        "||", op("||", op(">", st("settings.display.count"), 1), op("!=", draft("r_multiScreen"), 0)),
        op("!=", draft("r_multiScreen"), st("settings.baseline.r_multiScreen")))))
    doc.bind("settings_multiscreen.display", "settings_multiscreen", "display", op("select", span_shown, "block", "none"))
    span_status = note("settings_multiscreen-status", "#str_230088")
    span_status["properties"]["display"] = keyword("none")
    doc.bind("settings_multiscreen-status.display", "settings_multiscreen-status", "display",
             op("select", op("&&", span_shown, no(SPAN_ALLOWED)), "block", "none"))
    doc.bind("settings_multiscreen-status.text", "settings_multiscreen-status", "text",
             op("select", st("settings.display.spanAvailable"), "#str_230088", "#str_230089"))
    # #264: one Window Mode over r_fullscreen, r_borderless and
    # r_fullscreenDesktop (RenderSystem_init.cpp, sdl3_backend.cpp), where
    # three rows could be set in ways that did nothing. Exclusive Fullscreen
    # switches one display's mode and cannot span (BuildDisplayRequest refuses
    # it), so it waits while the draft expands across displays, as Expand's
    # Yes waits for a mode that can span.
    modes = listed("#str_232927", (0, 1, 2, 3))
    modes[3] = (*modes[3], op("==", draft("r_multiScreen"), 0))
    window_mode = choice(doc, "settings_window_mode", "#str_232926", x, "edit.window-mode", WINDOW_MODE, modes)
    gate(doc, "settings_window_mode", QUIET, None)
    doc.bind("settings_window_mode.display", "settings_window_mode", "display", op("select", mobile, "none", "block"))
    msaa = choice(doc, "settings_msaa", "#str_41093", x, edit("r_multiSamples"), draft("r_multiSamples"),
                  listed("#str_230020", (0, 2, 4, 8, 16)))
    gate(doc, "settings_msaa", both(QUIET, st("settings.msaaAvailable")), opacity=dim(st("settings.msaaAvailable"), 0.45))
    # FPS-05: what MSAA buys and costs, and the count the scene really draws with
    # where the renderer draws fewer samples than asked.
    msaa_help = note("settings_msaa-help", "#str_231768", 3)
    msaa_status = note("settings_msaa-status", "#str_231772", tint=rgb(VALUE, 0.85))
    msaa_status["properties"]["display"] = keyword("none")
    doc.bind("settings_msaa-status.display", "settings_msaa-status", "display",
             op("select", st("settings.msaa.clamped"), "block", "none"))
    doc.bind("settings_msaa-status.text", "settings_msaa-status", "text", st("settings.msaa.status"))
    vsync = row(doc, "settings_vsync", "#str_41092", "toggle", x, value=op("!=", draft("r_swapInterval"), 0), action="edit.r_swapInterval-on")
    gate(doc, "settings_vsync", EDITABLE)
    # The presets' frame cap (com_maxfps, 0 uncapped); a cap the list lacks
    # (Auto-Detect's display refresh on a power-limited device) shows none.
    framecap = choice(doc, "settings_framecap", "#str_232548", x, edit("com_maxfps"), draft("com_maxfps"),
                      listed("#str_232549", (30, 60, 75, 90, 120, 144, 165, 240, 360, 0)))
    gate(doc, "settings_framecap", EDITABLE)
    # HDR display output (VK-08). Vulkan follows these as they change (its
    # swapchain for the switch, the output pass for the levels), so they are
    # set at once through the adapter's player settings and read back from
    # their CVars, not drafted: the calibration pattern shows each choice as
    # it is made, and the adapter puts the pattern away when the page closes.
    # OpenGL and OpenGL ES present SDR, where the rows wait.
    def live_setting(cvar: str, kind: str) -> dict:
        doc.state[f"cvar.{cvar}"] = {"type": kind, "initial": {"number": 0, "boolean": False, "string": ""}[kind], "cvar": cvar}
        return st(f"cvar.{cvar}")
    hdr_request = live_setting("r_hdrOutput", "number")
    hdr_peak_cvar = live_setting("r_hdrOutputPeak", "number")
    hdr_paper_cvar = live_setting("r_hdrOutputPaperWhite", "number")
    hdr_sdr_curve_cvar = live_setting("r_hdrOutputSDRCurve", "number")
    hdr_pattern = live_setting("r_hdrOutputCalibration", "number")
    doc.actions.update({
        # The check box covers Off and Automatic; 2, any HDR surface whatever the display reports, is console-only.
        "set.r_hdrOutput": {"operation": "settings.player.set", "input": "boolean",
                            "arguments": {"cvar": "r_hdrOutput", "value": op("select", {"input": "value"}, 1, 0)}},
        "open.hdrCalibration": {"operation": "settings.player.set",
                                "arguments": {"cvar": "r_hdrOutputCalibration", "value": 2}},
        "close.hdrCalibration": {"operation": "settings.player.set",
                                 "arguments": {"cvar": "r_hdrOutputCalibration", "value": 0}},
        **{f"reset.{cvar}": {"operation": "settings.player.set", "arguments": {"cvar": cvar, "value": 0}}
           for cvar in ("r_hdrOutputPeak", "r_hdrOutputPaperWhite", "r_hdrOutputSDRCurve")},
        **{f"set.{cvar}": {"operation": "settings.player.set", "input": "number", "arguments": {"cvar": cvar, "value": {"input": "value"}}}
           for cvar in ("r_hdrOutputPeak", "r_hdrOutputPaperWhite", "r_hdrOutputSDRCurve")}})
    hdr = row(doc, "settings_hdr", "#str_233574", "toggle", x, value=op("!=", hdr_request, 0), action="set.r_hdrOutput")
    # Levels in nits; the first entry, 0, leaves the level to the display or
    # the operating system. A level the list lacks (set in the console) shows none.
    hdr_peak = choice(doc, "settings_hdr_peak", "#str_233575", x, "set.r_hdrOutputPeak", hdr_peak_cvar,
                      listed("#str_233582", HDR_PEAK_LEVELS))
    hdr_paper = choice(doc, "settings_hdr_paper", "#str_233576", x, "set.r_hdrOutputPaperWhite",
                       hdr_paper_cvar, listed("#str_233583", HDR_PAPER_LEVELS))
    hdr_calibration = button_row(doc, "settings_hdr_calibration", "#str_233577", x, "#str_234165", {"event": "hdrCalibrationOpen"})
    hdr_renderer = both(op("!=", st("settings.render.backend"), "gl"), op("!=", st("settings.render.backend"), "gles"))
    gate(doc, "settings_hdr", both(LIVE, hdr_renderer), opacity=dim(hdr_renderer, 0.45))
    hdr_on = both(hdr_renderer, op("!=", hdr_request, 0))
    for ident in ("settings_hdr_peak", "settings_hdr_paper", "settings_hdr_calibration"):
        gate(doc, ident, both(LIVE, hdr_on), opacity=dim(hdr_on, 0.45))
    doc.events.update({
        "hdrCalibrationOpen": [{"op": "if", "condition": both(LIVE, hdr_on), "then": [{"op": "action", "action": "open.hdrCalibration"}]}],
        "hdrCalibrationClose": [{"op": "action", "action": "close.hdrCalibration"}],
        "hdrCalibrationReset": [
            {"op": "action", "action": "reset.r_hdrOutputPeak"},
            {"op": "action", "action": "reset.r_hdrOutputPaperWhite"},
            {"op": "action", "action": "reset.r_hdrOutputSDRCurve"},
        ],
    })
    hdr_calibration_modal = hdr_calibration_overlay(doc, hdr_on, hdr_peak_cvar, hdr_paper_cvar, hdr_sdr_curve_cvar, hdr_pattern, touch)

    # EXPERIMENTAL: the renderer's opt-in previews in the manner of id Tech 6
    # (froxel volumetric lighting, screen-space reflections and bounce light,
    # dynamic resolution, GPU skinning), each off by default and until now
    # console-only (docs/user/advanced-screen-space-lighting.md,
    # docs/user/temporal-presentation.md). The renderer follows every one of
    # them from the next frame, so like HDR Output they are set at once through
    # the adapter's player settings and read back from their CVars, never
    # drafted: no preset sets them, and Apply, Auto-Detect and the reset marks
    # leave them alone. Each CVar is registered by every renderer module, so
    # the page can read it under any back end; the Vulkan render thread
    # (r_vkRenderThread) is the Vulkan module's alone and stays console-only.
    # OpenGL ES draws none of the three lighting effects, where those rows wait.
    for cvar in EXPERIMENTAL_SWITCHES:
        doc.actions[f"set.{cvar}"] = {"operation": "settings.player.set", "input": "boolean",
                                      "arguments": {"cvar": cvar, "value": {"input": "value"}}}
    for cvar in ("r_volumetricResolution", "r_rayTracing", "r_dynamicResolutionMinScale", "r_md5Subdivision"):
        doc.actions[f"set.{cvar}"] = {"operation": "settings.player.set", "input": "number",
                                      "arguments": {"cvar": cvar, "value": {"input": "value"}}}
    switches = {cvar: live_setting(cvar, "boolean") for cvar in EXPERIMENTAL_SWITCHES}
    rt_available = live_setting("r_rayTracingAvailable", "boolean")
    rt_status_cvar = live_setting("r_rayTracingStatus", "string")
    experimental_note = note("experimental-note", "#str_233596", 4)
    volumetrics = row(doc, "settings_volumetrics", "#str_233587", "toggle", x, value=switches["r_rendererFroxelVolumetrics"],
                      action="set.r_rendererFroxelVolumetrics")
    volumetric_detail = choice(doc, "settings_volumetric_detail", "#str_233588", x, "set.r_volumetricResolution",
                               live_setting("r_volumetricResolution", "number"), listed("#str_233589", VOLUMETRIC_RESOLUTIONS))
    ssr = row(doc, "settings_ssr", "#str_233590", "toggle", x, value=switches["r_rendererSSR"], action="set.r_rendererSSR")
    ssgi = row(doc, "settings_ssgi", "#str_233591", "toggle", x, value=switches["r_rendererSSGI"], action="set.r_rendererSSGI")
    ray_tracing = choice(doc, "settings_ray_tracing", "#str_234117", x, "set.r_rayTracing",
                         live_setting("r_rayTracing", "number"), listed("#str_234118", RAY_TRACING_MODES))
    ray_tracing_status = note("settings_ray_tracing-status", "#str_234123", 2, tint=rgb(VALUE, 0.85))
    ray_tracing_status["properties"]["display"] = keyword("none")
    doc.bind("settings_ray_tracing-status.display", "settings_ray_tracing-status", "display",
             op("select", rt_available, "none", "block"))
    doc.bind("settings_ray_tracing-status.text", "settings_ray_tracing-status", "text",
             op("select", op("==", rt_status_cvar, "requires_vulkan"), "#str_234120",
                op("select", op("==", rt_status_cvar, "no_rt_extensions"), "#str_234121",
                   op("select", op("==", rt_status_cvar, "fallback_active"), "#str_234122", "#str_234123"))))
    dynamic = row(doc, "settings_dynamic_resolution", "#str_233592", "toggle", x, value=switches["r_rendererDynamicResolution"],
                  action="set.r_rendererDynamicResolution")
    dynamic_minimum = choice(doc, "settings_dynamic_minimum", "#str_233593", x, "set.r_dynamicResolutionMinScale",
                             live_setting("r_dynamicResolutionMinScale", "number"), listed("#str_233594", DYNAMIC_MINIMUM_SCALES))
    skinning = row(doc, "settings_gpu_skinning", "#str_233595", "toggle", x, value=switches["r_gpuSkinning"], action="set.r_gpuSkinning")
    md5_subdivision = choice(doc, "settings_md5_subdivision", "#str_234128", x, "set.r_md5Subdivision",
                             live_setting("r_md5Subdivision", "number"), listed("#str_234129", MD5_SUBDIVISION_LEVELS))
    screen_lighting = op("!=", st("settings.render.backend"), "gles")
    for ident in ("settings_volumetrics", "settings_ssr", "settings_ssgi"):
        gate(doc, ident, both(LIVE, screen_lighting), opacity=dim(screen_lighting, 0.45))
    volumetrics_on = both(screen_lighting, switches["r_rendererFroxelVolumetrics"])
    gate(doc, "settings_volumetric_detail", both(LIVE, volumetrics_on), opacity=dim(volumetrics_on, 0.45))
    gate(doc, "settings_ray_tracing", both(LIVE, rt_available), opacity=dim(rt_available, 0.45))
    gate(doc, "settings_dynamic_resolution", LIVE)
    gate(doc, "settings_dynamic_minimum", both(LIVE, switches["r_rendererDynamicResolution"]),
         opacity=dim(switches["r_rendererDynamicResolution"], 0.45))
    gate(doc, "settings_gpu_skinning", LIVE)
    gate(doc, "settings_md5_subdivision", LIVE)
    # A sized window (#265): Borderless Window covers the display, so only a
    # bordered window takes the window size.
    windowed = both(no(draft("r_fullscreen")), no(draft("r_borderless")))
    # The display resolution, custom size and refresh rate size only an
    # exclusive fullscreen (r_fullscreen 1, r_fullscreenDesktop 0); a window
    # takes the window size and desktop fullscreen the desktop's.
    exclusive = both(draft("r_fullscreen"), no(draft("r_fullscreenDesktop")))
    sizing_live = both(LIVE)
    width = size_row(doc, "settings_window_width", "#str_229946", x, edit("r_windowWidth"), "r_windowWidth", 320)
    height = size_row(doc, "settings_window_height", "#str_229947", x, edit("r_windowHeight"), "r_windowHeight", 240)
    for ident in ("settings_window_width", "settings_window_height"):
        gate(doc, ident, both(sizing_live, windowed), opacity=dim(windowed, 0.45))
    mode = choice(doc, "settings_display_mode", "#str_229975", x, "display.mode", st("settings.display.mode.selected"),
                  [(st(f"settings.display.mode.{index}.label"), index) for index in range(system_display_catalog.MODE_SLOTS)],
                  count=st("settings.display.mode.optionCount"))
    hint = note("dimensions-hint", "#str_230024", 3)
    custom_w = size_row(doc, "settings_custom_width", "#str_229948", x, "size.r_customWidth", "r_customWidth", 320)
    custom_h = size_row(doc, "settings_custom_height", "#str_229949", x, "size.r_customHeight", "r_customHeight", 240)
    for ident in ("settings_custom_width", "settings_custom_height"):
        gate(doc, ident, both(sizing_live, exclusive), opacity=dim(exclusive, 0.45))
    refresh = choice(doc, "settings_display_refresh", "#str_229945", x, "display.refresh", st("settings.display.refresh.selected"),
                     [(st(f"settings.display.refresh.{index}.label"), index) for index in range(system_display_catalog.REFRESH_SLOTS)],
                     count=st("settings.display.refresh.optionCount"))
    for ident in ("settings_display_mode", "settings_display_refresh"):
        gate(doc, ident, both(QUIET, EXCLUSIVE_LISTS, draft("r_fullscreen")), opacity=dim(both(EXCLUSIVE_LISTS, draft("r_fullscreen")), 0.45))
    for ident in ("settings_window_width", "settings_window_height", "settings_display_mode", "dimensions-hint",
                  "settings_custom_width", "settings_custom_height", "settings_display_refresh"):
        doc.bind(f"{ident}.display", ident, "display", op("select", mobile, "none", "block"))

    # IMAGE QUALITY: resolution, anti-aliasing and filtering, and the
    # surfaces the renderer draws; EFFECTS: the lighting and post-processing.
    brightness = slider_pair(doc, "settings_brightness", "#str_200148", x, "r_brightness", 0.5, 2, 0.1, 2)
    toggles = {}
    for ident, key, setting, action in (
            ("settings_specular", "#str_200161", "r_skipSpecular", "-enabled"),
            ("settings_bump", "#str_200162", "r_skipBump", "-enabled"), ("settings_sky", "#str_223009", "r_skipSky", "-enabled"),
            ("settings_bloom", "#str_41082", "r_bloom", None),
            ("settings_tonemap", "#str_41084", "r_hdrToneMap", None),
            ("settings_motionblur", "#str_232553", "r_motionBlur", None),
            # The game's depth of field: the weapon wheel's focus and scripted
            # cinematic focus (r_dof, the capture camera, stays console-only).
            ("settings_depthoffield", "#str_232914", "r_depthOfField", None)):
        value = draft(setting) if action is None else no(draft(setting))
        toggles[ident] = row(doc, ident, key, "toggle", x, value=value, action=edit(setting) + (action or ""))
    # Ambient Occlusion (REN-10): Off, SSAO, HBAO or GTAO in one choice over r_ssao
    # and r_ssaoMethod. The console-only reference (method 3) reads as GTAO.
    toggles["settings_ssao"] = choice(doc, "settings_ssao", "#str_232633", x, "edit.ambient-occlusion",
                                      op("select", draft("r_ssao"), op("+", op("min", draft("r_ssaoMethod"), 2), 1), 0),
                                      listed("#str_232634", (0, 1, 2, 3)))
    # Shadows: one choice over the presets' shadow ladder, where Enable Shadows
    # and Shadow Maps were two switches and the quality only a preset's.
    levels = listed("#str_233301", tuple(range(SHADOW_CUSTOM + 1)))
    levels[SHADOW_CUSTOM] = (*levels[SHADOW_CUSTOM], False)
    toggles["settings_shadows"] = choice(doc, "settings_shadows", "#str_233300", x, "edit.shadow-quality", shadow_level(), levels)
    # #238: animated characters shadow themselves under shadow-mapped lights;
    # it means nothing while shadows or shadow maps are off.
    self_shadow = row(doc, "settings_character_self_shadow", "#str_232513", "toggle", x,
                      value=draft("r_shadowMapCharacterSelfShadow"), action=edit("r_shadowMapCharacterSelfShadow"))
    anisotropy = choice(doc, "settings_anisotropy", "#str_232550", x, edit("image_anisotropy"), draft("image_anisotropy"),
                        listed("#str_232551", (1, 2, 4, 8, 16)))
    postaa = choice(doc, "settings_postaa", "#str_41094", x, edit("r_postAA"), draft("r_postAA"), listed("#str_41095", (0, 1, 2, 3, 4)))
    ambient_on = row(doc, "settings_ambient_enabled", "#str_223002", "toggle", x, value=op(">", draft("r_forceAmbient"), 0),
                     action="edit.ambient-enabled")
    ambient = slider_pair(doc, "settings_ambient", "#str_223003", x, "r_forceAmbient", 0, 1, 0.025, 3)
    crt = row(doc, "settings_crt", "#str_41090", "toggle", x, value=draft("r_crt"), action=edit("r_crt"))
    irradiance = row(doc, "settings_irradiance", "#str_41107", "toggle", x, value=draft("r_useLightGrid"), action=edit("r_useLightGrid"))
    preload = row(doc, "settings_lightgrid_preload", "#str_42820", "toggle", x, value=draft("r_lightGridPreload"),
                  action=edit("r_lightGridPreload"))
    gate(doc, "settings_lightgrid_preload", QUIET)
    preload_help = note("settings_lightgrid_preload-help", "#str_42821", 3)
    preload_status = note("settings_lightgrid_preload-status", "#str_230081", tint=rgb(VALUE, 0.85))
    preload_status["properties"]["display"] = keyword("none")
    doc.bind("settings_lightgrid_preload-status.display", "settings_lightgrid_preload-status", "display",
             op("select", st("settings.lightGrid.mapLoaded"), "block", "none"))
    doc.bind("settings_lightgrid_preload-status.text", "settings_lightgrid_preload-status", "text",
             op("select", st("settings.lightGrid.pending"), "#str_230078",
                op("select", st("settings.lightGrid.consumed"), op("select", st("settings.lightGrid.effective"), "#str_230079", "#str_230080"),
                   "#str_230081")))
    renderer = choice(doc, "settings_renderer", "#str_41103", x, edit("r_renderer"), draft("r_renderer"), listed("#str_41104", ("best", "arb2")))
    gate(doc, "settings_renderer", both(QUIET, st("settings.renderer.available")),
         opacity=op("select", st("settings.renderer.available"), dim(QUIET), 0.45))
    renderer_status = note("settings_renderer-status", "#str_230082", tint=rgb(VALUE, 0.85))
    renderer_status["properties"]["display"] = keyword("none")
    doc.bind("settings_renderer-status.display", "settings_renderer-status", "display", op("select", op(
        "&&", st("settings.renderer.fallback"), op("==", draft("r_renderer"), st("settings.baseline.r_renderer"))), "block", "none"))
    self_shadowing = both(EDITABLE, draft("r_shadows"), draft("r_useShadowMap"))
    gate(doc, "settings_character_self_shadow", self_shadowing, opacity=dim(self_shadowing))
    for ident in ("settings_brightness", "settings_brightness_number", "settings_shadows", "settings_specular", "settings_bump",
                  "settings_sky", "settings_bloom", "settings_ssao", "settings_tonemap", "settings_postaa", "settings_ambient_enabled",
                  "settings_ambient", "settings_ambient_number", "settings_crt", "settings_irradiance", "settings_anisotropy",
                  "settings_motionblur", "settings_depthoffield"):
        if TOUCH_PAIR_PLAIN and ident.endswith("_number"):
            continue
        gate(doc, ident, EDITABLE, None if ident.endswith("_number") else 0.4)

    marked = lambda node: preset_mark(doc, node, changed[node["id"]][0])
    for ident in ("settings_shadows", "settings_specular", "settings_bump", "settings_sky", "settings_bloom", "settings_ssao",
                  "settings_tonemap", "settings_motionblur", "settings_depthoffield"):
        toggles[ident] = marked(toggles[ident])
    msaa, postaa, anisotropy, crt, irradiance = (marked(node) for node in (msaa, postaa, anisotropy, crt, irradiance))

    tabs = [
        ("graphics", "#str_41098", [
            [heading("#str_41098"), preset, autodetect, backend, gpu, renderer, renderer_status, restart, active, notice],
            [heading("#str_230018"), ui_scale, text_scale, aspect, reset, fit]]),
        ("screen", "#str_41099", [
            [heading("#str_229900"), device, span, span_status, window_mode, vsync, framecap, hdr, hdr_peak, hdr_paper,
             hdr_calibration],
            [heading("#str_229943"), width, height, mode, hint, custom_w, custom_h, refresh]]),
        ("image", "#str_41101", [
            [heading("#str_41101"), brightness, scale, msaa, msaa_help, msaa_status, postaa, anisotropy],
            [heading("#str_41102"), toggles["settings_specular"], toggles["settings_bump"], toggles["settings_sky"], ambient_on, ambient]]),
        ("effects", "#str_229963", [
            [heading("#str_232546"), toggles["settings_shadows"], self_shadow, irradiance, preload,
             preload_help, preload_status],
            [heading("#str_232547"), toggles["settings_bloom"], toggles["settings_ssao"], toggles["settings_tonemap"],
             toggles["settings_motionblur"], toggles["settings_depthoffield"], crt]]),
        ("experimental", "#str_233584", [
            [heading("#str_233585"), volumetrics, volumetric_detail, ssr, ssgi, ray_tracing, ray_tracing_status, experimental_note],
            [heading("#str_233586"), dynamic, dynamic_minimum, skinning, md5_subdivision]]),
    ]

    # APPLY CHANGES under the columns' trailing end, the service's message
    # (or the number drafts') before it.
    message_text = op("select", op("&&", op("&&", st("ui.numberDraftsPending"), IDLE),
                                        op("||", op("==", st("settings.phase"), 0), op("==", st("settings.phase"), 1))),
                      st("ui.numberDraftMessage"), st("settings.message"))
    if touch:
        # The touch document (retained_touch): APPLY CHANGES a big button
        # under the lists, the message beside it or over it.
        from retained_touch import Sizes, button as touch_button, touch_footer
        apply = touch_button(Sizes(None), doc.timelines.items, "settings_apply", "#str_200241", {"event": "apply"},
                             width=220, primary=True, margin_bottom=0)
        gate(doc, "settings_apply", CAN_APPLY)
        message = label("settings-message", "#str_230007", {**typeface("lowpixel", 14, 18, [1, 1, 1, 0.8]),
                                                            "white-space": keyword("normal")})
        footer = touch_footer("settings-footer", message, apply)
    else:
        apply_w = max(text_width("marine", text, APPLY_TEXT) for text in any_text("#str_200241").values()) / U + 40
        apply_left = CONTENT_LEFT + CONTENT_W - apply_w
        apply = primary_plate(doc, "settings_apply", "#str_200241", 0, 0, apply_w, APPLY_H, event="apply",
                              label_box=(28.0, 4.0, apply_w - 32, 22.0), text=APPLY_TEXT, marker=(9.0, 8.0, 14.0))
        apply["properties"]["opacity"] = number(1)
        fixed_text(doc, apply)   # the label keeps its size on the plate
        gate(doc, "settings_apply", CAN_APPLY)
        message_w = U * (apply_left - CONTENT_LEFT - 12)
        # The message: one line centred on APPLY CHANGES' height, more lines (a
        # long status, a large text size) growing up into the room above.
        message = label("settings-message", "#str_230007", {**absolute(left=0, bottom=(U * APPLY_H - 18) / 2, width=message_w - 21),
                        "display": keyword("block"), **typeface("lowpixel", 14, 18, [1, 1, 1, 0.8]), "white-space": keyword("normal")})
        status = group("settings-status", {**absolute(left=21, top=0, width=message_w - 21, height=U * APPLY_H),
                                           "pointer-events": keyword("none")}, [message])
        footer = group("settings-footer", absolute(left=U * CONTENT_LEFT, top=U * FOOTER_TOP, width=U * CONTENT_W, height=U * APPLY_H), [
            status, group("settings-actions", absolute(left=U * (apply_left - CONTENT_LEFT), top=0, width=U * apply_w, height=U * APPLY_H),
                           [apply])])
        check_system_text([("#str_230019", 2), ("#str_230024", 3), ("#str_230088", 2), ("#str_230089", 2), ("#str_42821", 3),
                           ("#str_230078", 2), ("#str_230079", 2), ("#str_230080", 2), ("#str_230081", 2), ("#str_230082", 2),
                           ("#str_230145", 3), ("#str_231768", 3), ("#str_231769", 2), ("#str_231770", 2), ("#str_231771", 2),
                           ("#str_231772", 2), ("#str_233596", 4), ("#str_234120", 2), ("#str_234121", 2),
                           ("#str_234122", 2), ("#str_234123", 2)], U * apply_w, message_w)
    doc.bind("settings-message.text", "settings-message", "text", message_text)

    # The pages' bounds hold every list the rows unfold.
    def activate(focus: list) -> list:
        return [{"op": "setState", "values": {"page.discardVisible": False}}, {"op": "action", "action": "begin"}, *focus]
    # SCREEN's first rows show only on desktop (or with several displays); mobile opens on VSync.
    device_shown = next(binding["value"]["args"][0] for binding in doc.bindings if binding["id"] == "settings_display_device.display")
    focus = lambda control: {"op": "focus", "control": control}
    screen_first = [{"op": "if", "condition": mobile, "then": [focus("settings_vsync")],
                     "else": [{"op": "if", "condition": device_shown, "then": [focus("settings_display_device")],
                               "else": [{"op": "if", "condition": span_shown, "then": [focus("settings_multiscreen")],
                                         "else": [focus("settings_window_mode")]}]}]}]
    if touch:
        from retained_touch import touch_subpage as frame
    else:
        frame = settings_subpage
    built = frame(doc, PREFIX, "#str_229900", tabs, activate=activate, overlays=[*dialogs(doc), hdr_calibration_modal], back_event="onBack",
                  back_id="settings_back", slots=SLOTS, footer=[footer], body=BODY, first_focus={"screen": screen_first})
    # Hide desktop-only SCREEN sections and unit wrappers on phones and tablets.
    built.setdefault("bindings", []).append({"id": "settings-screen-head-1.display", "node": "settings-screen-head-1",
                                             "property": "display", "value": op("select", mobile, "none", "block")})
    if touch:
        built["bindings"].append({"id": "settings_multiscreen-unit.display", "node": "settings_multiscreen-unit",
                                  "property": "display", "value": op("select", span_shown, "block", "none")})
        built["bindings"].append({"id": "settings_display_mode-unit.display", "node": "settings_display_mode-unit",
                                  "property": "display", "value": op("select", mobile, "none", "block")})
    # A column's outer edge holds the focus on the row as it does on a row
    # without a mark, whose mark is the last control of its unit.
    for node in MARKED:
        node["control"].setdefault("navigation", {}).setdefault("right", node["id"])
    MARKED.clear()
    return finish(built)


def finish(document: dict) -> dict:
    """What the page adds to the sub-page: the dialogs, and a typed number
    not yet committed (which the Menu button and Keep editing return to),
    hold the tab still, and the dialogs take the pointer off the page; Back
    answers only while the service is idle; the presentation variables and
    the contract notes."""
    blocked = op("||", op("||", st("settings.confirmationVisible"), st("page.discardVisible")), st("ui.numberDraftsPending"))
    # Bound properties take explicit base values.
    def node(within: dict, ident: str):
        if within["id"] == ident:
            return within
        return next((found for child in within.get("children", []) if (found := node(child, ident))), None)
    node(document["root"], "settings-panel")["properties"]["pointer-events"] = keyword("auto")
    node(document["root"], "settings_back")["properties"]["opacity"] = number(1)
    for name, steps in list(document["events"].items()):
        if name in ("onTabPrevious", "onTabNext") or name.startswith("tab_"):
            document["events"][name] = [{"op": "if", "condition": no(blocked), "then": steps}]
    bindings = document["bindings"]
    tabs = [name[4:] for name in document["events"] if name.startswith("tab_")]
    for ident in tabs:
        # The touch document's categories are its list's buttons.
        control = f"tab-{ident}" if node(document["root"], f"tab-{ident}") else f"touch-tab-{ident}"
        found = next((binding for binding in bindings if binding["node"] == control and binding["property"] == "enabled"), None)
        if found:
            found["value"] = op("&&", no(blocked), found["value"])
        else:
            bindings.append({"id": f"{control}.enabled", "node": control, "property": "enabled", "value": no(blocked)})
    bindings.append({"id": "settings-panel.pointer-events", "node": "settings-panel", "property": "pointer-events",
                     "value": op("select", op("||", st("settings.confirmationVisible"), both(
                         both(st("page.discardVisible"), EDITABLE), no(st("settings.confirmationVisible")))), "none", "auto")})
    bindings.append({"id": "settings_back.enabled", "node": "settings_back", "property": "enabled", "value": no(st("settings.busy"))})
    bindings.append({"id": "settings_back.opacity", "node": "settings_back", "property": "opacity", "value": dim(no(st("settings.busy")))})
    document["presentationVariables"] = {name: {"type": document["state"][key]["type"], "initial": document["state"][key]["initial"],
                                                "value": st(key)} for name, key in PRESENTED}
    document["aliases"] = {name: {"variable": name} for name, _key in PRESENTED}
    document["extensions"] = {"openq4": EXTENSIONS}
    return document


EXTENSIONS = {
    "scope": "The SYSTEM settings page, generated by tools/ui/retained_system.py: a SETTINGS sub-page whose GRAPHICS, SCREEN, "
             "IMAGE QUALITY and EFFECTS tabs edit the settings service's draft, applied with APPLY CHANGES and confirmed with Keep or Revert, "
             "and whose EXPERIMENTAL tab sets the renderer's opt-in previews at once. "
             "Every stock setting works here, so ui_retained opens it; ui_retainedSystem opens it without ui_retained.",
    "sourceContract": "docs/dev/ui/system-settings-contract.md",
    "visualContract": "docs/dev/ui-visual-design.md",
    "numberFields": {"pairs": {"settings_brightness": "settings_brightness_number", "settings_ambient": "settings_ambient_number"},
                     "proposalPolicy": "Explicit typed commit to the same settings draft; no slider-step quantization.",
                     "scope": "Each slider's typed number shares its row; the adapter holds typed text as a number draft until "
                              "Enter commits it, and Apply waits for every draft."},
    "presets": {"source": "src/framework/PerformancePreset.cpp",
                "scope": "Source-backed preset and Auto-Detect draft editing. Apply runs the batch as one journaled attempt: one "
                         "device restart, a sound restart for a layout or EFX change, and the status notice #str_230076 while "
                         "the draft holds a change that finishes at the next start.",
                "localization": ["#str_229976", "#str_229977", "#str_229978"],
                "proposalPolicy": "Popup highlight is transient. Selected value follows authoritative draft readback before "
                                  "acknowledgement."},
    "interfaceSettings": {"scope": "UI and text sizes edit the SYSTEM draft and take effect through Apply. Reset sizes changes only "
                                   "these two draft values.",
                          "localization": ["#str_230015", "#str_230016", "#str_230017", "#str_230018", "#str_230019"],
                          "catalogVersion": 2},
    "displayControls": {"scope": "Display Device, Expand Across Displays, Window Mode and MSAA edit the "
                                 "draft. Window Mode sets r_fullscreen, r_borderless and r_fullscreenDesktop in one patch. Apply uses owned Keep/Revert recovery; unsupported device requests do not bypass validation.",
                        "displayLists": "settings.display.* keys from system_display_catalog.py: owner-only lists the settings "
                                        "service builds from the display topology.",
                        "deviceRow": "Auto and the device list slots; hidden on one display unless the draft names a display the "
                                     "list lacks or holds a change not yet applied, and hidden without lists.",
                        "spanRow": "No or Yes over r_multiScreen; spanning needs the list to allow it and a borderless window or "
                                   "desktop fullscreen, and a line under the row says which is missing.",
                        "msaaAvailability": "Read-only renderer observation; an unavailable renderer disables MSAA.",
                        "localization": ["#str_229900", "#str_229912", "#str_229914", "#str_229915", "#str_200059", "#str_230088",
                                         "#str_230089", "#str_232926", "#str_232927", "#str_41093",
                                         "#str_230020"]},
    "dimensionControls": {"source": "Legacy custom-size entry selects r_mode=-1; new selection and dimension changes share one owned "
                                    "draft patch.",
                          "validation": "Exact decimal integers within renderer bounds; intermediate size tuples remain drafts and "
                                        "cannot Apply until the complete display request validates.",
                          "availability": "Window size is editable in a windowed, bordered draft. Custom fullscreen size, Display Resolution "
                                          "and Refresh Rate are editable with Exclusive policy.",
                          "lists": "Display Resolution and Refresh Rate pick a slot of the published mode and refresh lists with the "
                                   "list token (display.mode, display.refresh)."},
    "experimental": {"scope": "Volumetric Lighting, Volumetric Detail, Screen-Space Reflections, Screen-Space Bounce Light, Ray Tracing, "
                              "Dynamic Resolution, Lowest Resolution, GPU Skinning and Character Mesh Detail set their CVars at once through "
                              "settings.player.set (FindPlayerSetting) and read them back; no preset, Apply, Auto-Detect or reset mark touches them.",
                     "settings": list(EXPERIMENTAL_SWITCHES) + ["r_volumetricResolution", "r_rayTracing", "r_dynamicResolutionMinScale",
                                                                "r_md5Subdivision"],
                     "localization": [f"#str_{233584 + index}" for index in range(20)] + [f"#str_{234117 + index}" for index in range(7)]
                                     + [f"#str_{234128 + index}" for index in range(3)]},
    "renderOptions": {"scope": "Preload Light Grids edits the draft; Apply completes it without Keep/Revert and the next map load "
                               "uses it. The status line names what the loaded map does with its light grids.",
                      "confirmationTitle": {"recoveryPhase": 3, "recovery": "#str_230077", "otherwise": "#str_229993"},
                      "preloadRow": {"control": "settings_lightgrid_preload", "setting": "r_lightGridPreload",
                                     "status": {"pending": "#str_230078", "preloads": "#str_230079", "streams": "#str_230080",
                                                "noGrids": "#str_230081"}},
                      "rendererRow": {"control": "settings_renderer", "setting": "r_renderer", "values": ["best", "arb2"],
                                      "fallbackNotice": "#str_230082"},
                      "localization": ["#str_229993", "#str_230077", "#str_230073", "#str_230074", "#str_230075", "#str_230076",
                                       "#str_42820", "#str_42821", "#str_230078", "#str_230079", "#str_230080", "#str_230081",
                                       "#str_41103", "#str_41104", "#str_230082"]},
}
