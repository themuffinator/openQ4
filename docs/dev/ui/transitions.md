# Retained show and hide transitions

This records how the retained interface (`ui_retained 1`, the `.rui`
documents) shows and hides its transient elements. The timings are section 8's
motion tokens in [ui-visual-design.md](../ui-visual-design.md#8-motion-transitions-and-sound);
this page says which element uses which token and how it is built. The
classic GUI (`ui_retained 0`) is unchanged.

Every transition here is brief, moves only opacity and transform, and never
delays input: a control is usable the moment it is current, and the motion
only confirms what changed.

| Element | Show | Hide | Built in |
| --- | --- | --- | --- |
| Tooltip | `tooltip`: 100 ms opacity and a 4 dp drift into place | `popover.leave`: 80 ms linear opacity, unless another tooltip replaces it at once | `tools/ui/retained_tooltips.py`, `Runtime.cpp` (`UpdateTooltip`) |
| Choice list (drop-down) | `popover.enter` timing: 100 ms opacity, ease-out | `popover.leave`: 80 ms linear opacity, where it stood, taking no pointer | `ValueControlView.cpp` (`Popup`) |
| Sibling pages (settings tabs, the in-game multiplayer card's pages) | `page.enter`: from 60 ms to 220 ms, cubic (0.16, 1, 0.3, 1), 12 dp in from the side the page lies on, with opacity | 80 ms linear opacity with an 8 dp departure the other way (see the deviation below) | `tools/ui/retained_page_motion.py` |
| Create Server's tabs | The new tab's rows replace the old at once and fade in over 160 ms on `page.enter`'s curve; opacity alone, since the column scrolls and a slide would part it from its scrollbar | At once (replaced) | `tools/ui/retained_create_server.py` |

Modals, notices, the detail card and the screen choreography already had
their own section 8 motion and are not changed here.

## Tooltips

A document's `tooltip` definition may name a `leave` timeline beside `enter`
([tooltips.md](tooltips.md)). When a tooltip goes without another taking its
place (the pointer leaves the row, a press or key quiets it), the runtime
plays `leave` and keeps the text in the tooltip's state for the timeline's
duration, so the card stays shown while it fades; then it empties the state
and writes the card's authored values back, so a tooltip shown later without
an entrance (a replacement) is never left invisible. A tooltip that shows
again mid-exit cancels the exit and comes back at rest. The exit starts from
wherever the entrance had reached, since a play retargets from the current
value. `UiDocumentTest` (`CheckTooltipSchema`) holds the schema and
`RetainedUiTest` (`CheckTooltip`) the exit.

## Choice lists

Lists keep their placement code untouched: the fade is a factor on the
popup's existing `filter: opacity()`, which already carries the canonical
ancestors' opacity into the portal. A new opening fades in; a list that was
shown fades out after it closes, at its last placement, with
`pointer-events: none` so a click reaches the rows beneath, and is hidden when
the fade ends. A list reopened mid-exit fades in from where it stood. While a
list fades, the runtime presents a layout pass each frame
(`ValueControlView::Fading`); a settled page still skips layout and replays
recorded frames as before. A pick still closes the list at once as far as
input is concerned (the value is committed and shows in the row); only the
picture lingers for 80 ms.

The stock `list.unfold` grew the list's height over 150 ms. That would re-lay
out the popup each frame and fight its measured placement and scroll
readback, so the retained list uses the popover's opacity timing instead.

## Sibling pages

**Deviation from `page.leave`.** Taken literally, the leaving page eases
out over 140 ms on cubic (0.4, 0, 1, 1) while the arriving page fades in from
the first frame. A mid-switch capture of GAME OPTIONS (1 December 2026)
showed both pages at more than half strength, their rows' labels printed over
each other, which is exactly the distraction these transitions must avoid. So
the switch is sequenced: the leaving page fades out over 80 ms while it moves
8 dp away, and the arriving page waits 60 ms and then settles in by 220 ms,
so at most 20 ms has both faintly visible. The switch keeps `page.enter`'s
220 ms total and curve.

`retained_page_motion.py` builds two timelines per page: `show-<page>` brings
it in from the trailing side (from an earlier page) and `show-<page>-back`
from the leading side (from a later one); the tab event picks one by
comparing the page it leaves with the page it opens. Every page authors an
identity `transform`, and a page that has left drifts back to it while
invisible, so pages at rest hold no offset. `place-<page>` still shows a page
at once, at rest. The Awakening copies use the same timelines, which is what
section 6's "Within a level" asks for.

## Reduced motion

`ui_retainedReducedMotion` keeps opacity fades within 80 ms and drops the
slides and drifts (`Motion.cpp` jumps non-opacity tracks to their last key);
the list fade is likewise capped at 80 ms.

## Cost

Only opacity, filter and transform change: no element is resized, so no
transition re-lays out the page's rows. A list's fade repaints its popup for
at most 100 ms, and a page at rest is as it was before (identity transform,
full opacity), so resting menus keep skipping layout and replaying frames.
