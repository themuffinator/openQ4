"""Files & Storage modal overlay for the retained GAME OPTIONS screen
(Phase 2 user file management).

Follows retained_vr.setup_modal's section 6 confirmation modal construction so
Marine, Awakening and Touch variants inherit the same 45-degree frame, focus
wrapping, tall-view scaling and Back/DONE dismissal.

Controls:
  - Screenshot Folder mode (Pictures / Save Folder / Custom) + native OS Browse
  - Video Folder mode (Videos / Save Folder / Custom) + native OS Browse
  - Clear Regenerable Cache (showing live measured cache size)
  - Direct Open Folder buttons for Screenshots, Videos, Saves, Demos, Config,
    Logs and Crashes (hidden whenever storage.canOpenFolder is false: on
    Android and iOS, in SteamOS Gaming Mode and while VR presents).

The touch variant builds the modal inside retained_touch.touch_geometry(),
which sets MODAL_W, COLUMN_W and ROW_PITCH here to the touch dialog's and
row's: its rows then stand taller than the desktop's, so the list keeps the
desktop's height and scrolls.
"""
from __future__ import annotations

from build_retained_screens import (ST_READ, U, Document, absolute, confirmation, group, keyword, label, rgb, typeface)
from retained_saves import PLACEHOLDER
from retained_settings_rows import COLUMN_W, ROW_PITCH, button_row, requires, rows_value_column, setting_row

MODAL = "storageModal"
SHOW = f"{MODAL}Show"
TITLE = "#str_234200"                 # Files & Storage
DONE = "#str_232772"                  # DONE
MODAL_W = 490.0                       # dp: vrSetupModal's, the settings column and its margins
NOTE_TOP, NOTE_H = 44.0, 24.0         # dp: single-line storage mode + save root summary
ROWS_TOP = NOTE_TOP + NOTE_H + 6.0    # dp
ROWS_MAX_H = 432.0                    # dp: the desktop's twelve rows; taller rows scroll in a list this high

VALUE_VERBS = ("storageScreenshotMode", "storageVideoMode")
SESSION_VERBS = (
    "storageBrowseScreenshots",
    "storageBrowseVideos",
    "storageClearCache",
    "storageOpenScreenshots",
    "storageOpenVideos",
    "storageOpenSaves",
    "storageOpenDemos",
    "storageOpenConfig",
    "storageOpenLogs",
    "storageOpenCrashes",
)

OPEN_FOLDER_ROWS = (
    ("storage_openscreenshots", "#str_234216", "storageOpenScreenshots"),
    ("storage_openvideos", "#str_234217", "storageOpenVideos"),
    ("storage_opensaves", "#str_234218", "storageOpenSaves"),
    ("storage_opendemos", "#str_234219", "storageOpenDemos"),
    ("storage_openconfig", "#str_234220", "storageOpenConfig"),
    ("storage_openlogs", "#str_234221", "storageOpenLogs"),
    ("storage_opencrashes", "#str_234222", "storageOpenCrashes"),
)

# Descriptor tuples used to compute a shared value_x column across every row
# with a value/choice control.
_SIZING_ROWS = (
    ("choice", "storage_screenshotmode", "#str_234210", "storageScreenshotMode", ("#str_234211", (0, 1, 2))),
    ("button", "storage_screenshotbrowse", "#str_234212", "storageBrowseScreenshots", None),
    ("choice", "storage_videomode", "#str_234213", "storageVideoMode", ("#str_234214", (0, 1, 2))),
    ("button", "storage_videobrowse", "#str_234215", "storageBrowseVideos", None),
    ("button", "storage_clearcache", "#str_234223", "storageClearCache", None),
)


def _add_ellipsis(row: dict, ident: str) -> None:
    for child in row.get("children", ()):
        if child.get("id") == f"{ident}-value":
            child["properties"]["text-overflow"] = keyword("ellipsis")


def storage_modal(doc: Document, *, strogg: bool = False) -> dict:
    """FILES & STORAGE: section 6 modal holding capture destinations, native
    folder pickers, cache clearing and desktop Open Folder actions."""
    doc.state.update({
        "storage.modeLabel": {"type": "string", "initial": "#str_234207"},
        "storage.summary": {"type": "string", "initial": ""},
        "storage.screenshotMode": {"type": "number", "initial": 0},
        "storage.screenshotPathShort": {"type": "string", "initial": ""},
        "storage.videoMode": {"type": "number", "initial": 0},
        "storage.videoPathShort": {"type": "string", "initial": ""},
        "storage.cacheSize": {"type": "string", "initial": ""},
        "storage.canOpenFolder": {"type": "boolean", "initial": False},
        "storage.canBrowse": {"type": "boolean", "initial": False},
    })
    for verb in VALUE_VERBS:
        doc.actions[verb] = {
            "operation": "session.menuValue",
            "input": "number",
            "arguments": {"command": verb, "value": {"input": "value"}},
        }
    for verb in SESSION_VERBS:
        doc.session(verb, verb)

    value_x = rows_value_column(_SIZING_ROWS)
    shot_entries = [(("#str_234211", index), index) for index in range(3)]
    vid_entries = [(("#str_234214", index), index) for index in range(3)]

    row_shot_mode = setting_row(
        doc, "storage_screenshotmode", "#str_234210", "choice", value_x,
        value={"state": "storage.screenshotMode"}, action="storageScreenshotMode", entries=shot_entries,
    )
    row_shot_browse = button_row(
        doc, "storage_screenshotbrowse", "#str_234212", value_x,
        {"state": "storage.screenshotPathShort"}, {"action": "storageBrowseScreenshots"},
    )
    _add_ellipsis(row_shot_browse, "storage_screenshotbrowse")
    requires(doc, row_shot_browse, {"state": "storage.canBrowse"})

    row_vid_mode = setting_row(
        doc, "storage_videomode", "#str_234213", "choice", value_x,
        value={"state": "storage.videoMode"}, action="storageVideoMode", entries=vid_entries,
    )
    row_vid_browse = button_row(
        doc, "storage_videobrowse", "#str_234215", value_x,
        {"state": "storage.videoPathShort"}, {"action": "storageBrowseVideos"},
    )
    _add_ellipsis(row_vid_browse, "storage_videobrowse")
    requires(doc, row_vid_browse, {"state": "storage.canBrowse"})

    row_clear_cache = button_row(
        doc, "storage_clearcache", "#str_234223", value_x,
        {"state": "storage.cacheSize"}, {"action": "storageClearCache"},
    )

    built = [row_shot_mode, row_shot_browse, row_vid_mode, row_vid_browse, row_clear_cache]

    open_display = {"op": "select", "args": [{"state": "storage.canOpenFolder"}, "block", "none"]}
    full_label_x = U * COLUMN_W
    for ident, label_key, verb in OPEN_FOLDER_ROWS:
        row = button_row(doc, ident, label_key, full_label_x, None, {"action": verb})
        doc.bind(f"{ident}.display", ident, "display", open_display)
        built.append(row)

    # Read as the dialog builds: touch_geometry sets MODAL_W, COLUMN_W and
    # ROW_PITCH. Rows taller than the desktop's scroll in its list's height,
    # so DONE stays under them inside the dialog.
    margin = (MODAL_W - U * COLUMN_W) / 2
    full_h = U * ROW_PITCH * len(built)
    rows_h = min(full_h, ROWS_MAX_H)
    note_face = typeface("r_strogg", 14, 22, rgb(ST_READ, 0.85)) if strogg else typeface("lowpixel", 14, 22, [1, 1, 1, 0.78])
    summary = label(
        f"{MODAL}-note", PLACEHOLDER,
        {
            **absolute(left=margin, top=NOTE_TOP, width=U * COLUMN_W, height=NOTE_H),
            **note_face,
            "white-space": keyword("nowrap"),
            "overflow": keyword("hidden"),
            "text-overflow": keyword("ellipsis"),
        },
    )
    doc.bind(f"{MODAL}-note.text", f"{MODAL}-note", "text", {"state": "storage.summary"})

    rows_props = {
        **absolute(left=margin, top=ROWS_TOP, width=U * COLUMN_W, height=rows_h),
        "display": keyword("flex"),
        "flex-direction": keyword("column"),
    }
    if full_h > rows_h:
        rows_props["overflow"] = keyword("auto")
    parts = [summary, group(f"{MODAL}-rows", rows_props, built)]
    actions_dp = ROWS_TOP + rows_h + 12.0
    height_u = round((actions_dp + 45.0 + 18.0) / U, 1)
    # A dialog as narrow as a touch row fits its title to it in every language.
    return confirmation(
        doc, MODAL, TITLE, PLACEHOLDER, None,
        close_key=DONE, wide_title=True, fit_title=True, contents=parts, width_dp=MODAL_W,
        height_u=height_u, top_u=round((480.0 - height_u) / 2.0, 1),
        actions_u=round(actions_dp / U, 1), initial="storage_screenshotmode", strogg=strogg,
    )
