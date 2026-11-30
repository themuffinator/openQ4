# Create Server audit (30 November 2026)

> **Development status:** This describes the current source tree, not the 0.15.0 package. See [release status](../../user/release-status.md).

The retained Create Server page (`tools/ui/retained_create_server.py`,
generated into `guis/menu/createserver.rui`) was checked against every server
setting the game and engine declare, against the visual specification
([ui-visual-design.md](../ui-visual-design.md), sections 5, 7 and 13.4) and
against what a host expects of a modern server page. The player's guide is
[Hosting from the game](../../user/server-setup.md#hosting-from-the-game).

## What was wrong

- **Missing settings.** The multiplayer rounds since 15 November (MP-12 to
  MP-19) added server settings that only the console could set. The missing
  ones were the match type (`g_matchProfile`), so a competitive match could
  not be hosted from the menu at all, and the admin and referee passwords and
  the message of the day. Also missing: the ready-up share
  (`si_warmupReadyPercentage`, Muff Mode's `g_warmup_ready_percentage`), the
  countdown, round time, scoreboard time, the end-of-match map vote and
  announcements, the timeout length, team locks, forfeits of empty teams, the
  disconnect pause, the rejoin window, spectator chat, the open caster view,
  the hit-feedback and aim-assist policies, the vote rules, the tick rate,
  connections per address and the records.
- **Flat lists.** Each tab was one list of up to 16 rows with no grouping and
  no scrollbar, so a tab that scrolled gave no sign of it.
- **No explanations.** The settings pages gained tooltips on 27 November;
  Create Server had none.
- **Stock wording.** Several labels were the 2005 popup's ("Do Warmup",
  "Ready Mode", "Allow Server Side Mods", "Server Upstream Rate", "VIEW
  LOCAL SERVER BAN LIST") beside newer ones. Two tab names were mixed case
  while two were capitals.

## What changed

- **24 settings and 3 text fields more.** Each is one row in
  `RETAINED_CREATE_SETTINGS` or `RETAINED_CREATE_TEXTS`
  (`src/framework/Session_menu.cpp`) and in the generator's `SETTINGS`. List
  values are each CVar's own seconds, percent, Hz or players. Two settings
  map values:
  - The **match type** is Casual or Competitive. Competitive writes the
    chosen game type's competitive profile (the game's
    `MPRecommendedMatchProfileForGameType`, by game-type name), and the
    profile follows the game type when it changes and when the server starts
    (`Session_SyncRetainedCreateProfile`). A host therefore cannot start a
    profile that does not fit the game type.
  - The **ready share** is a percentage of `si_warmupReadyPercentage`. The
    default stays 0.51.
- **Sections.** Every tab opens on an upper-case Lowpixel section heading
  (section 5's `text.heading`) over a faint olive rule. A heading takes no
  focus. MATCH has GAME, PLAYERS, START and AFTER THE MATCH. RULES has
  GAMEPLAY, TEAMS, ENDING EARLY, PAUSES AND RETURNS, SPECTATORS and WHAT
  PLAYERS MAY USE. MODIFIERS has PRESET, MODIFIERS and TUNING. SERVER has
  SERVER, ACCESS, ADMINISTRATION, VOTING, NETWORK and RECORDS.
- **A scrollbar.** The settings column carries the map list's scrollbar at
  its trailing edge.
- **Tooltips on every row** (`retained_tooltips.py` now serves
  `createserver`). The generator fails on a value row without one.
- **Modern labels.** The stock-worded rows have new openQ4 strings: Game Type,
  Warmup, Ready-Up, Spectators, Voting, Voice Chat, Server-Side Mods, Upload
  Rate, Require Password, Join Password, Forced Models, Ban List, Timeouts per
  Side and Overtime (seconds). The stock strings stay for the stock page. The
  tabs read MATCH, RULES, MODIFIERS and SERVER.
- **Dependencies.**
  - The ready share needs warmup and ready-up.
  - The timeout length needs timeouts. Timeouts apply in team modes and, since
    the match commands round, in Duel.
  - Team locks, forfeits of empty teams and the disconnect pause apply in team
    modes.
  - Spectator chat and the caster view need spectators.
  - The vote rules need voting.
  - The round time shows only in the round modes.

Strings `#str_233800`-`#str_233856` (labels, value lists and the number row's
message), `#str_233860`-`#str_233878` (headings) and `#str_233900`-`#str_233981`
(tooltips) are in all twelve `*_openq4.lang` tables.

## Evidence

- `tools/tests/mp_create_server_contract.py` pins the required settings, the
  headings, the tooltips, the strings and the ready-share default.
- The native retained-screens test checks the new rows' verbs and text
  fields, the heading layout, the RULES and SERVER openings and the Ban List
  row. Its `mp-pages`, `pages`, `menus`, `pointer-reach`, `mp-card`,
  `mp-vote-match`, `mp-admin`, `mp-settings-welcome`, `optics` and safe-area
  groups pass.
- `ui_retained_gate.py`'s session checks follow the new tables.
- The `createserver` and new `createserver-sections` capture scenarios show
  every tab's sections, a tooltip and the scrollbar on OpenGL at 1280x720.

## Not done

- Horde's rows (waves, lives and Horde over The Awakening) joined the GAME
  section once its game type landed (MP-26); they show only while Horde is
  chosen.
- Vulkan captures, a tall (portrait) capture and other languages by eye.
  The generator's fit checks cover every language's labels and values.
