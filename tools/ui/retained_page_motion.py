#!/usr/bin/env python3
# Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
"""Motion between the sibling pages of one screen: a settings page's tabs and
the in-game multiplayer card's pages.

Section 8 of docs/dev/ui-visual-design.md gives sibling pages `page.enter`
and `page.leave`. Taken literally (the leaving page easing out over 140 ms
while the arriving one fades in from the start), both pages stood at more
than half strength for most of the switch and their rows' text overlapped
(measured in a mid-switch capture, 1 December 2026). So the two are
sequenced: the page leaving fades out over 80 ms as it departs 8 dp, and the
page arriving waits 60 ms, then slides 12 dp in from the side it lies on and
fades in on page.enter's fast ease-out, settled by 220 ms. Going to a later
tab the new page comes in from the trailing side, going to an earlier one
from the leading side, as the tab strip lies.

Only opacity and transform move, so a switch takes no layout pass. A page
that has left drifts back to rest while it is invisible, so every page at rest
holds the identity transform. Reduced motion jumps the slides and keeps the
fades within 80 ms (Motion.cpp).
"""
from __future__ import annotations

from build_retained_screens import number, track, transform

PAGE_ENTER_MS = 220                       # section 8's page.enter: the switch settles by here
PAGE_ENTER_DELAY_MS = 60                  # the arriving page waits while the other clears
PAGE_ENTER_EASE = [0.16, 1, 0.3, 1]
PAGE_ENTER_DP = 12.0
PAGE_LEAVE_MS = 80                        # the leaving page is gone by here (page.leave's 140 ms overlapped)
PAGE_LEAVE_EASE = [0.33, 0, 0.67, 1]      # its 8 dp departure eases in and out
PAGE_LEAVE_DP = 8.0
PAGE_SWITCH_MS = max(PAGE_ENTER_MS, PAGE_LEAVE_MS)


def switch_tracks(pages: list[str], index: int, forward: bool) -> list:
    """Tracks that bring `pages[index]` in and take every other page out:
    `forward` when it lies after the page it replaces."""
    side = 1 if forward else -1
    arriving = pages[index]
    # The 1 ms key puts the arriving page at its start at once, and it holds
    # there until the delay: a play retargets its first key from the page's
    # current value, and a hidden page still holds its authored opacity 1.
    start = transform(tx=side * PAGE_ENTER_DP)
    result = [
        track(arriving, "opacity", [(0, number(0)), (1, number(0)), (PAGE_ENTER_DELAY_MS, number(0), PAGE_ENTER_EASE),
                                    (PAGE_ENTER_MS, number(1))]),
        track(arriving, "transform", [(0, start), (1, start), (PAGE_ENTER_DELAY_MS, start, PAGE_ENTER_EASE), (PAGE_ENTER_MS, transform())]),
    ]
    for page in pages:
        if page == arriving:
            continue
        # Every other page fades from where it stands, which leaves hidden
        # pages at 0, and drifts back to rest once it is invisible.
        result.append(track(page, "opacity", [(0, number(1)), (PAGE_LEAVE_MS, number(0)), (PAGE_SWITCH_MS, number(0))]))
        result.append(track(page, "transform", [(0, transform(), PAGE_LEAVE_EASE), (PAGE_LEAVE_MS, transform(tx=-side * PAGE_LEAVE_DP)),
                                                (PAGE_SWITCH_MS, transform())]))
    return result


def place_tracks(pages: list[str], index: int) -> list:
    """Tracks that show `pages[index]` at rest at once and hide the others."""
    result = []
    for position, page in enumerate(pages):
        shown = number(1 if position == index else 0)
        result.append(track(page, "opacity", [(0, shown), (1, shown)]))
        result.append(track(page, "transform", [(0, transform()), (1, transform())]))
    return result


def add_switch_timelines(doc, pages: list[str], index: int, name: str, complete: str) -> None:
    """`name` comes in from the trailing side, `name-back` from the leading."""
    doc.timelines.add(name, PAGE_SWITCH_MS, switch_tracks(pages, index, True), complete=complete)
    doc.timelines.add(f"{name}-back", PAGE_SWITCH_MS, switch_tracks(pages, index, False), complete=complete)


def play_switch(leaving_state: str, index: int, name: str) -> dict:
    """The step that plays the switch to page `index` once `leaving_state`
    holds the page it replaces."""
    return {"op": "if", "condition": {"op": "<", "args": [{"state": leaving_state}, index]},
            "then": [{"op": "playTimeline", "timeline": name}],
            "else": [{"op": "playTimeline", "timeline": f"{name}-back"}]}
