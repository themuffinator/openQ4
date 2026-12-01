# New user interface

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

The [visual specification](../ui-visual-design.md),
[product register](../ui/product-requirements.md),
[machine-readable requirements](../ui/product-requirements.json) and
[migration manifest](../ui/migration-manifest.json) retain the full product contract.
This roadmap adopts all **317 active requirements, 358 current source/include-bound
migration variants and seven final gates**. UI-10 reconciled retail/base/Awakening
mounts while preserving the historical 271-entry manifest. The denominator follows
effective source changes; it is not a fixed completion target. Scope contradictions
remain explicitly paired with UI-05 and cannot grant migration acceptance.
Archiving their original plans does not remove requirements,
renumber IDs or accept a GUI. Stable `product:`/`original:` references retain their
archived provenance; new scheduling belongs here.

## UI completion checkpoints

**Estimate: 31%; 2/11 tasks closed.** The full product denominator includes
runtime/toolkit, editor, artwork, source-bound migration and platform acceptance,
not just the visible menu pages. The current [register](../ui/product-requirements.json)
has **120 partial and 197 pending active requirements**, with none verified;
the [manifest](../ui/migration-manifest.json) has **358 pending variants** and all
seven final gates remain pending.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| UI-01 — Partial | Settings hub, GAME/CONTROLS/AUDIO, Load Defaults, DISPLAY (with presets applied there) and Player Setup exist; current scaling/tall layouts and effect/readback increments recorded. Settings tree audit (20 November 2026): tabs and sections grouped by what each row changes, GAME OPTIONS' VIEW WEAPON and ACCESSIBILITY tabs, DISPLAY's EFFECTS tab, and Frame Rate Cap, Anisotropic Filtering, Shadow Maps and Motion Blur rows ([retained screens](../ui/retained-screens.md#the-settings-tree-audit-20-november-2026)). Dependent rows (23 November 2026): a row another setting turns off is dimmed and skipped on every retained settings page, each dependency checked against the code ([settings structure](../settings-menu-structure.md#dependent-rows)). DISPLAY's EXPERIMENTAL tab (29 November 2026): the renderer's console-only previews (volumetric lighting, SSR, SSGI, dynamic resolution, GPU skinning) as rows that apply at once ([settings structure](../settings-menu-structure.md#experimental-rows-apply-at-once)). | Complete settings transactions/failure/restart/capability matrix; real-font/state coverage; production SYSTEM editor round trip and device/platform acceptance. |
| UI-02 — Partial | Binding capture, contextual prompts, controller navigation, touch scrolling and right-stick detail/preview handling exist; 27 November: the interface-variant selector and 48 dp touch reach (AND-04.1/AND-04.2, [contract](../ui/interface-variants.md)). | Production native IME wiring, shaping/fallback/graphemes, accessibility exposure; physical controller families, composition/focus/hotplug and locale/layout matrix. |
| UI-03 — Partial | Roster scrolling/identity guards, save-browser/details, Strogg confirmations, server focus/empty states and objective markers have scoped evidence. | Tourney/watch and Match Control flows, catalogs beyond 128, remaining target-identity/role operations, handoffs and actual task/failure completion. |
| UI-04 — Partial | Retained menus/HUDs and specific implant/vehicle/cinematic surfaces have implementation or captures. | Accept every required source/include variant's behavior and artwork; world terminals, script/timeline provenance, per-instance state and exactly-once commands. |
| UI-05 — Partial | Awakening scope clauses reconciled; fresh-profile hit-feedback defaults repaired without overwriting opt-ins. | Remaining artwork/default-policy exceptions, vector fidelity, motion and visual review; approve exceptions explicitly. |
| UI-06 — Partial | DocumentEdit/history/prepared-view foundations exist. | Production editor shell, hierarchy/properties/layout, vectors/masks, components, timelines/bindings, localization and recovery; real SYSTEM round trip for GATE-003/004. |
| UI-07 — Partial | Scoped runtime measurements, preset/device layout checks and loading repaint/mesh optimizations exist. | Title/System CPU budget failures, GPU cost, idle-machine/GLES checks, cold/long-document cases and 1,000-cycle resource qualification. |
| UI-08 — Partial prerequisites only | Working routes and refreshed inventory provide cutover inputs. | All seven gates; accepted behavior/artwork/editor/performance across required platforms; external-mod legacy policy and dedicated packaging. |
| UI-09 — Partial | Retained adapter/control foundations, generated images, stale-action guards and typed animated model scenes exist. | Complete controls/components and public adapter semantics, text queries/bindings, world output/input, timers/instances and save/restart integration. |
| UI-10 — Closed | Effective retail/base/Awakening inventory refreshed to 358 bound variants; stale acceptance invalidated with positive/negative controls. | Maintain the denominator after source/include changes; inventory closure does not accept a GUI. |
| UI-11 — Closed | Separate acceptance transition implemented, hardened and independently reviewed (29 November 2026); records are frozen once recorded, withdrawn scope takes down what stood on it, and inventory revisions withdraw changed resources; 32 acceptance, 14 archive and 8 inventory fixtures. | Maintain the tooling. Accepting a requirement or resource with it, from committed and reviewed per-requirement and per-resource evidence, belongs to the task that owns that scope. |

Completion must advance through the existing dependencies:

1. **Finish the production vertical slice (UI-01/UI-06/UI-07/UI-09).**
   - Edit, undo, save, recover and reopen SYSTEM and a component/transition.
   - Run the packaged result in SP/MP and judge architecture and measured cost.
2. **Complete and accept the wider product (UI-02 through UI-05/UI-09).**
   - Prove toolkit semantics and input/accessibility before bulk corpus acceptance.
   - Bind each migrated resource to current sources and behavior/artwork evidence.
3. **Approve acceptance and cutover (UI-11/UI-08).**
   - Review the transition tooling separately; reject stale or incomplete evidence.
   - Close the seven gates and explicit legacy-mod/platform policies together.

## UI task evidence and acceptance

- [ ] **UI-01 — P1, implementation: complete production settings and essential
  pages.** GAME, CONTROLS, AUDIO, Load Defaults and Player Setup are implemented
  in the retained interface, with the bounded evidence below. Finish their full
  transaction and qualification scope. Preset and mixed-effect transactions
  apply since 10 November, when SYSTEM left its opt-in scope (below). Demonstrate real
  effect/readback, persistence, cancel/revert, failed Apply,
  interrupted writes, restart, device/capability changes and stale-owner rejection
  in SP/MP. Localize every display string and preserve current working pages.
  Progress, 23 October: [external settings refresh](../ui/external-settings-refresh.md)
  closes the stale selection recorded on 22 October after console
  `applyPerformancePreset`. Clean pages adopt current values; dirty drafts and
  unfinished numeric text remain protected, with explicit conflict feedback.
  Native and windowed SP/OpenGL/MP/Vulkan gameplay checks cover this subset.
  The remaining settings/effect/editor and platform qualification stays open.
  Progress, 25 October: the [AUDIO page](../ui/retained-screens.md#the-audio-page-25-october-2026)
  is reconstructed in the retained interface with every stock row; each change
  applies at once and every value reads back from the engine. Later that day
  the [GAME OPTIONS page](../ui/retained-screens.md#the-game-options-page-25-october-2026)
  followed with its 79 rows in eight sections, then the
  [CONTROLS page](../ui/retained-screens.md#the-controls-page-25-october-2026)
  with its 49 bindings and key capture; the stock settings screen now arrives
  on no panel, so its buttons choose the retained pages. Progress, 26 October:
  the [SETTINGS page](../ui/retained-screens.md#the-settings-page-26-october-2026)
  replaces the settings screen's level from the title and the pause, with
  Load Defaults' question; DISPLAY still opens the stock panel unless the
  SYSTEM page is on. Player Setup remained at this checkpoint; its later
  implementation/readback and layout evidence is recorded below.
  Progress, 28 October: the SETTINGS hub and Load Defaults work stranded in
  the earlier UI worktree is integrated in the main checkout. SETTINGS from
  the Strogg pause now opens the hub rather than its Load Game document;
  returning preserves the correct pause family. Native navigation/fallback
  coverage and current windowed engine captures qualify this bounded change;
  The SYSTEM/editor round trip and broader acceptance remain open; Player Setup's
  later implementation and bounded verification are recorded below.
  Later that day, the [model-scene foundation](../ui/document-format.md#model-scenes)
  adds the real animated renderDef host needed by Player Setup: typed root/head/
  weapon scenes, per-part skins and bounded native targets. Native suites and
  GL/Vulkan gameplay pose captures pass, including Vulkan resource resets;
  late fixture precache warnings and broader lifecycle/visual gates remain.
  This foundation did not itself deliver Player Setup; the later page and its
  bounded verification are recorded below.
  Progress, 31 October: CONTROLS, GAME OPTIONS and AUDIO are now
  [sub-pages of the SETTINGS page](../ui/retained-screens.md#the-settings-sub-pages-31-october-2026)
  in the main menu's construction (visual specification 1.29, `FLOW-068`),
  replacing the drafted full-screen panels: sections are tabs and no tab has
  more than two columns. The opt-in SYSTEM page followed the same day as the
  [DISPLAY sub-page](../ui/retained-screens.md#the-system-page-as-a-settings-sub-page-31-october-2026)
  (GRAPHICS, SCREEN and IMAGE QUALITY tabs, generated by
  `tools/ui/retained_system.py`; visual specification 1.30), and the
  settings rows then learned to
  [follow the text size](../ui/retained-screens.md#settings-rows-follow-the-text-size-31-october-2026)
  (visual specification 1.31).
  Portrait views of 3:4 and taller now stand each tab in one larger,
  scrolling column, and GAME OPTIONS' fine sliders take typed values
  ([portrait and typed numbers](../ui/retained-screens.md#portrait-views-and-typed-numbers-31-october-2026)).
  The menu levels (title, pauses, SETTINGS, Single Player, Campaign and
  Multiplayer) then met the
  [text-scale contract](../ui/retained-screens.md#menu-levels-follow-the-text-size-31-october-2026)
  too (visual specification 1.32, `LAY-004`); at that checkpoint Player Setup,
  the Mods dialog, Objectives and the list/form pages still kept their 100 %
  rows. The 2-3 November increments below extend their scaling.
  In views of 3:4 and taller the same menu levels now
  [stand in one column](../ui/retained-screens.md#menu-levels-in-tall-views-31-october-2026)
  that uses the height (visual specification 1.33, `LAY-021`), and so do
  [the list pages](../ui/retained-screens.md#list-pages-in-tall-views-31-october-2026)
  (Load and Save Game, Demos, Create Server and Join Game; visual
  specification 1.34) and
  [the remaining pages](../ui/retained-screens.md#more-pages-in-tall-views-1-november-2026),
  the Arena page in
  [two blocks of its own](../ui/retained-screens.md#the-arena-page-in-tall-views-1-november-2026)
  (visual specification 1.35). Menu levels and the fixed-growth pages then
  took their column in
  [every portrait view that holds it](../ui/retained-screens.md#every-portrait-view-and-other-aspect-ratios-1-november-2026)
  (visual specification 1.36). On a touchscreen the menus' lists now
  [drag with the finger](../ui/retained-screens.md#touch-in-the-menus-1-november-2026),
  a moved touch is no longer a tap and a finger leaves no cursor or hover
  behind; a press lights at touch-down, a released list keeps going as
  inertia and lights its rim at either end, a swipe across a tab strip
  changes tab and a 500 ms long-press opens a button's detail (`INP-014`
  partial; haptics and device qualification remain).
  Progress, 2 November: Player Setup has
  [edited in place](../ui/retained-screens.md#player-setup-edits-in-place-2-november-2026)
  on the Multiplayer page since 28 October; an engine capture now confirms
  each change applies and reads back. Text size and tall views remained at that
  checkpoint and gained implementation in the 3 November increment below.
  The Multiplayer page also gained DEMOS, which opens the
  [Demos page as a sub-page](../ui/retained-screens.md#demos-as-a-multiplayer-sub-page-2-november-2026)
  (`FLOW-050`); the title's plinth keeps MODS, UPDATES, CREDITS and EXIT.
  The same day the list pages' rows began to
  [follow the text size](../ui/retained-screens.md#list-pages-follow-the-text-size-2-november-2026)
  (Load and Save Game, Demos, Join Game and Create Server's maps), with Load
  Game's and Demos' details stacked over a shrinking picture and their
  furniture at its size (`LAY-004` partial).
  Progress, 3 November: the
  [remaining pages follow the text size](../ui/retained-screens.md#the-remaining-pages-follow-the-text-size-3-november-2026)
  too: Create Server's options and advanced dialog, Player Setup and Join
  Game's search stack each setting's value under its label in a scrolling
  column; Restart Level, the campaign's difficulty and chapters, the Mods
  dialog, the Objectives page, Join Game's status, empty state, details card
  and entry dialogs, the Arena (with its ledger, reset question and
  entrance) and Credits grow their content while furniture keeps its size
  (`LAY-004` partial). Player Setup gained its tall arrangement. Engine
  qualification of real fonts across every state and the native editor
  remain.
  The same day Campaign became the campaign choice with
  [NEW GAME and CHAPTERS as its fourth-level children](../ui/retained-screens.md#chapters-as-a-level-of-its-own-3-november-2026)
  (`FLOW-050`): CHAPTERS is a page of its own through the same helper, and
  the difficulty page keeps only the difficulty, Turbo and START GAME. The
  classic campaign page is unchanged. Join Game gained
  [SPECTATE](../ui/retained-screens.md#spectate-on-join-game-3-november-2026)
  beside JOIN SERVER and the favorite toggle; a press of the left stick
  spectates and of the right one toggles the favorite, their glyphs on the
  plates since the prompt bar has no room for them (`FLOW-050`, `INP-011`).
  The menu levels' sections (Single Player, Campaign, Multiplayer and
  SETTINGS) now
  [summarize themselves](../ui/retained-screens.md#section-summaries-3-november-2026)
  in the content column while they are the subject, CAMPAIGN, ARENA, NEW
  GAME, CHAPTERS and CREATE SERVER over a levelshot, through a cardless detail
  definition (`FLOW-050`). Join Game's docked detail column for expanded
  layouts and the section layout remain.
  Progress, 5 November: Game Options > HUD gains
  [Opaque Menu Backing](../ui/retained-screens.md#opaque-menu-backing-5-november-2026),
  the accessibility alternative to the softened backdrop, on the retained and
  stock pages in every shipped language.
  Progress, 10 November: the retained DISPLAY page is the default under
  `ui_retained`. A Performance Preset or Auto-Detect chosen there applies
  through the [combined executor](../ui/settings-effect-execution.md#combined-executor):
  one journaled attempt with a device restart, a sound restart for a layout or
  EFX change and cold recovery in both directions. That emptied
  `RETAINED_SYSTEM_INCOMPLETE_SETTINGS`
  ([the gate](../ui/system-resolution-rows.md#the-gate)). The checked image and
  audio results, a visible exclusive-fullscreen Apply, the editor round trip
  and platform acceptance remain open.
  Progress, 11 November: the DISPLAY page starts
  [applying to the running renderer](../ui/settings-live-apply.md). V-Sync is an
  immediate setting, a texture batch reloads images in place, and a
  Performance Preset restarts no device on Vulkan unless it changes MSAA.
  The same day a display change (window size, fullscreen, borderless,
  display, mode, refresh) became a transition on the running device
  (`TryDisplayTransition`, render API 34), with Keep/Revert, recovery and a
  fallback to the restart unchanged.
  On a visible desktop every mode change and undo was a transition on both
  back ends, and Vulkan kept fullscreen and the return to a window.
  A transition no longer advances the restart count, which had made the
  retained interface reload every document (2 to 5 s to the first frame, now
  under 0.3 s), and a window that leaves fullscreen is centred.
  The game now rebuilds its scene targets when `r_multiSamples` changes, on
  both back ends, and Vulkan applies an MSAA change as a transition, so no
  Performance Preset restarts Vulkan's device.
  Remaining, in order: a focused Keep under borderless and exclusive
  fullscreen, and any Keep on OpenGL (the test window had no focus); and an
  image reload spread across frames.
  OpenGL's window is single-sample by default now (`r_glWindowMultisample`,
  1 on Apple): 3D views drawn straight to it go through a multisampled
  stand-in, so an MSAA change is a transition there too and no preset
  restarts OpenGL. At 4x the view-capture sequence matches the multisampled
  window (eleven of twelve images exactly); Intel, AMD, a visible window and
  the classic `renderDef` pages were not run.
  OpenGL now resizes its upload stream on the running device, so a preset
  restarts OpenGL only when it changes MSAA.
  Stage 4, the same day: a changed `image_ignoreHighQuality` re-parses the
  materials that read the hint, in the session, and Restart Renderer works
  inside a single-player game, which is saved, reloaded around and resumed
  (both directions between OpenGL and Vulkan ran in Air Defense 1). A GPU
  change, the Awakening campaign and multiplayer were not run; multiplayer
  is not carried.
  Stage 7, 21 November: a texture setting reloads only the images it reaches
  (each load keeps the reduction key it was built under), through the level
  load's file prefetch, and leaves generated and persistent images alone. A
  change during a level load is no longer lost for the images the load kept.
  Stage 8, the same day: the reload runs a few milliseconds each frame
  (`image_reloadFrameMsec`, default 4) instead of in one pause, and finishes
  behind the loading screen when a level load interrupts it. A normal-map
  change in Air Defense 1 went from one 1.2 to 1.4 s frame to 145 frames of
  at most 33 ms.
  Stage 9, the same day: a texture that decodes from its source (precompressed
  textures off, image programs) is decoded, resampled and compressed on image
  workers (`image_reloadWorkers`, default 2) from file reads the main thread
  recorded, with byte-identical results. With precompressed textures off the
  main thread's share fell from 15.5 to 27 s to 9 to 14 s, cache lookups aside.
  Left: the file work itself (cache lookups, source reads, cache writes) stays
  on the main thread, because the file system cannot open files off it.
- [ ] **UI-02 — P1, implementation and qualification: text, input and accessibility.**
  Finish in-field IME/composition, shaping/kerning/fallback/styles, grapheme editing,
  caret/candidate placement, binding capture, accessibility exposure and contextual
  prompts. Qualify shipped languages, long labels/breadcrumbs, portrait/ultrawide,
  text scale/density, keyboard/controller/touch and hotplug. Keep physical input
  acceptance distinct from handler/ownership unit tests.
  Connect `NativeInputDriver`/`WindowsTextSession` to production translators,
  bootstrap, activation and disposal; they currently have tests but no normal
  construction path. Require native-message/SDL routing, focus/loss/recreation,
  held-source handling and a working fallback before claiming live IME support.
  Progress, 23 October: [focus-following prompts](../ui/retained-screens.md#page-prompt-bars)
  give the pages' prompt bars Accept verbs that follow focus in the same frame:
  LOAD, DELETE, SAVE, PLAY and JOIN, from a button's new `prompt`, in every
  shipped language. Accept leaves the bar while no focused control can act.
  Contextual west/north prompts and the home screens' bars remain open.
  Progress, 24 October: [Prompt Style and Swap Confirm and Back](../ui/input-routing.md#settings-rows-24-october-2026)
  are rows in Game Options > Controller, bound to `in_promptStyle` and
  `in_swapConfirmBack` in every shipped language (`INP-011`). The triggers now
  [page lists](../ui/input-routing.md#list-paging-24-october-2026) a visible page at
  a time (PageUp/PageDown, Home/End) where a document declares no section events,
  and step a focused slider coarsely. Prompt glyphs for the triggers and remaining
  buttons, the right stick's detail scrolling and per-family controller runs remain.
  Progress, 24 October: the [Menu button](../ui/input-routing.md#menu-button-24-october-2026)
  closes the menus and resumes play from the pause's Save, Load and Restart Level
  pages. Later that day it [applies pending changes](../ui/input-routing.md#menu-button-24-october-2026)
  on the SYSTEM page and the Escape card's Admin page, and stays Back while a
  dialog or an open list holds the input. The Escape card's Match and Admin
  section strips end with [trigger glyphs](../ui/input-routing.md#trigger-glyphs-24-october-2026)
  for each controller family. The [joined lines](../ui/retained-screens.md#joined-lines-and-capitals-24-october-2026)
  that C++ assembled (list separators, the time in the mission, a save's date
  and time, the load time's decimal mark and unit) and the Demos page's
  capitals come from every language's table. The Admin page's Apply changes
  plate ends with the [Menu button's glyph](../ui/input-routing.md#menu-glyphs-24-october-2026),
  and Join Game's details card shows the [View button's](../ui/input-routing.md#view-glyphs-24-october-2026).
  The home screens and menu pages [wrap](../ui/input-routing.md#wrapping-menus-24-october-2026):
  Up and Down loop through each menu and its plinth links, skipping hidden entries.
  Confirmations and Restart Level wrap too, and scrolling lists remember their
  focus when a move comes back into them. The [View button](../ui/input-routing.md#view-button-24-october-2026)
  hides or shows Join Game's server details and, by default, shows the scores
  while held in play. The home screens, menu pages and multiplayer cards
  [fit views narrower than 4:3](../ui/retained-screens.md#narrow-views-24-october-2026)
  (5:4, portrait), and the list pages [grow their lists](../ui/retained-screens.md#tall-views-grow-the-lists-25-october-2026)
  into a tall view's extra height.
  Progress, 3 November: the [right stick](../ui/input-routing.md#right-stick-3-november-2026)
  scrolls a retained menu's detail area (a scrolling area that holds no
  control: the pause's Objectives page, the scoreboard and roster cards and
  long dialog bodies) and turns Player Setup's preview, with its Rotation
  slider following (`INP-011` partial). Physical per-family stick runs, View's
  details beyond Join Game and the sticks' glyphs remain.
- [ ] **UI-03 — P1, implementation: complete player and multiplayer workflows.**
  Finish tourney queue/arena/watch controls, model previews, full Match Control,
  map catalogs beyond 128 entries, stable refresh focus, contextual disabled
  reasons and role-specific vote operations. Finish identity protection for
  delayed remote mute packets and kick/admin targets across slot reuse.
  Complete save chapter and
  objective/play-time details, Strogg confirmations, loading handoffs, remote-load
  arsenal and MVD rosters. Qualify real task completion and failure/cancellation.
  Progress, 23 October: [full roster scrolling](../ui/multiplayer-menus.md#full-roster-scrolling-23-october-2026)
  removes the 16-row publication/document limit from Welcome, Players and the
  summary's Statistics/Scoreboard pages. Rows keep a 24 dp pitch beneath fixed
  headings; kick choices cover the engine's connection table. This bounded
  implementation does not change server capacity or accept the full UI-03 scope.
  Progress, 23 October: [player identity guards](../ui/player-identity.md) bind
  selections, local friend/mute marks and retained player requests to connection
  generations. Held and queued controls cannot follow a replacement occupant;
  stale selections return to the local player. Remote voice transport and other
  player-targeted flows remain open.
  Progress, 23 October: [save browser controls](../ui/save-browser.md) add date/name/
  location sorting, manual/autosave filters and explicit refresh to both page
  families. Selection and row focus follow filenames, typed names survive refresh,
  and catalog generations reject stale actions. The remaining save details and
  wider device/platform acceptance stay open.
  Progress, 23 October: [Strogg confirmations](../ui/retained-screens.md#strogg-confirmations)
  give the Strogg pause and its Save/Load pages dialogs in the Strogg family,
  translating from runes as they open. Ids, focus, soft focus and timing stay
  the stock dialog's. The construction derives from section 13.7's family rules
  and awaits art review under UI-05.
  Progress, 24 October: the Vote and Admin pages' [map catalogs](../ui/multiplayer-menus.md#map-catalogs-24-october-2026)
  hold 128 maps a game type instead of 48.
  Progress, 24 October: Join Game's [row focus follows its server](../ui/retained-screens.md#join-game-sub-page)
  through new orders, refreshes and filters, onto its page, as the choice
  already did; a server that leaves the list leaves the focus in place.
  Progress, 24 October: the lists' [empty states](../ui/retained-screens.md#empty-states-24-october-2026)
  offer the action that fixes them: CLEAR FILTERS on Load and Save Game,
  Demos and Join Game while a filter hides everything, and GET NEW LIST when
  Join Game's scan found no server, under a heading in every language.
  While a scan has found nothing yet, Join Game shows [loading rows](../ui/retained-screens.md#loading-rows-24-october-2026)
  at rest, and its first servers replace them with `row.reveal`. Retained pages
  gain section 13.13's [notices](../ui/retained-screens.md#notices-24-october-2026);
  Join Game's favorites use them, and a removal offers Undo for 8 s. The
  [notices are shared](../ui/retained-screens.md#shared-notices-and-a-lost-controller-25-october-2026)
  across the retained menus and say when a controller disconnects. Join
  Game's details card names its server [in full](../ui/retained-screens.md#full-server-names-25-october-2026),
  which the list cuts.
  Progress, 23 October: [save details](../ui/retained-screens.md#save-details)
  record each run's play time and difficulty in the persistent player info
  that every save header carries, without a save format change. CONTINUE and
  the Load Game page name them, the pause adds the run's total time, and
  objectives completed on a map survive loading its saves. Saves from earlier
  builds show neither. Chapter numbers on saves are not shown: the list names
  each save's mission.
  Progress, 23 October (landed 26 October): multiplayer
  [objective markers](../ui/remastered-hud.md#multiplayer-objective-markers-23-october-2026)
  now cover permanent flag bases, Arena CTF assault points and DeadZone zones,
  with icon-based status, distance only, bounded overlap and off-screen directions.
  Preserve their gameplay/state and projection coverage while completing the
  broader UI-03/UI-04 workflows. VR now projects bearings from the tracked head
  onto the stereo HUD plane; preserve simulated-runtime and geometric coverage.
  Real-headset comfort/readability and the full device matrix remain open.
  Visual specification 1.28 and register revision 20 add the scope as pending
  `FLOW-067`; no evidence record is bound yet.
  Progress, 3 November: [player-target guards](../ui/player-identity.md#mute-vote-and-admin-targets-3-november-2026)
  bind remote mute/unmute requests and retained Admin selections/actions to
  the selected connection, including authenticated rcon delivery. Classic
  menu player choices also retain their original identity. A kick vote
  aborts when its target disappears or is replaced, including during the
  passed-vote delay; a mixed vote applies none of its other changes.
  Vote requests before server admission, retained kick-choice drafts,
  Match Control rows and the wider device/platform matrix remain open.
  Progress, 4 November: [kick choice, draft and request identity](../ui/player-identity.md#kick-choice-draft-and-request-identity-4-november-2026)
  binds the retained choice to its ordered connection catalog and freezes that
  catalog with queued selections. A departed target blocks the entire draft
  until explicitly selected again or cleared. Both kick-request transports
  carry the selected identity and reject stale requests before server admission.
  Match Control rows and broader remote/device/platform qualification remain.
  Progress, 5 November: the multiplayer cards' Players lists gained the held
  scoreboard's [marks](../ui/multiplayer-menus.md#players-list-marks-and-team-refusals-5-november-2026):
  a skull with the row at half while dead or out of the Tourney, a BOT tag,
  and network-quality bars stepped by the game. French and Italian players now
  read the stock team-refusal messages in their language. Native card checks
  cover each mark, and a live OpenGL deathmatch with bots shows them in play;
  Vulkan and device qualification remain.
  Progress, 5 November: Kick and Ban on the Escape card's Admin page now
  [ask first](../ui/multiplayer-menus.md#kick-and-ban-confirmations-5-november-2026)
  in the stock confirmation, naming the player; YES acts on exactly that
  player's captured connection. Native checks and a Vulkan listen-server
  capture that kicks a bot cover the flow.
  The Match page's lists now hold a
  [full server's rows](../ui/multiplayer-menus.md#match-list-capacities-5-november-2026):
  64 team rows, 32 replacements, every proposal template and 32 pool maps,
  checked against Match Control's model at compile time. The model's 128
  team rows and history steps would put the Escape card past the runtime's
  16 MiB document limit, so those still hand off past a full server's.
- [ ] **UI-04 — P1, implementation and qualification: full GUI corpus migration.**
  Finish all HUD, wrist/comms, scope, vehicle, cinematic, terminal/world and scripted
  surfaces with source-bound retained lowering. Preserve legacy grouping/remainder
  and established conditional-alpha behavior; finish include, script and timeline
  provenance instead of reopening resolved native alpha semantics. Preserve
  per-entity instances, projected density
  and input, saves/checkpoints and exactly-once commands. Require accepted behavior
  and artwork for every resource; conversion counts do not close migration.
  Progress, 24 October: the Medical Labs implant overlay has
  [engine captures](../ui/remastered-hud.md#medical-labs-implant-captures-24-october-2026)
  through the level's own script at 4:3, 16:9, 21:9, 32:9 and 9:16 (`FLOW-062`).
  Progress, 9 November: the stock interface's player, multiplayer and vehicle HUD
  GUIs follow the Remastered layout outside Classic, with matching settings, the
  pickup merge, chat and standing, and save-compat revisions
  ([stock interface HUD layout](../ui/legacy-hud-layout.md)). This does not migrate
  or accept a GUI. The next inventory refresh (UI-10) picks up the edited
  GUIs and their revisions. The same day the stock multiplayer HUD gained the
  team modes' panels and flags, Tourney's strip and message bar, and the kill
  feed ([multiplayer groups](../ui/legacy-hud-layout.md#multiplayer-groups)).
  Progress, 10 November: the stock HUDs take the HUD scale and opacity, the
  multiplayer one gained the follow card, vote card and respawn prompt, and
  sizes and offsets were measured against the retained HUD in paired captures
  ([evidence](../ui/legacy-hud-layout.md#evidence-10-november-2026)). The
  Awakening's on-foot HUD follows the layout too, from a definition generated
  from `hud.gui` that the engine reads in place of the expansion's script
  ([evidence](../ui/legacy-hud-layout.md#the-awakening-10-november-2026)), and so
  do its dropship gun, MCC gun and speeder bike HUDs, generated from
  `vehicles/hud.gui`
  ([evidence](../ui/legacy-hud-layout.md#the-awakenings-vehicles-10-november-2026)).
  Its GEV HUD, which no map uses, keeps the expansion's script.
  The stock interface's Single Player, Campaign, Arena and Demos pages stand in
  the stock page frame the retained pages share, its Multiplayer page lists the
  retained page's sections, and its menus answer the arrow keys
  ([stock interface menus](../ui/legacy-menu-layout.md)). Both CONTROLS pages
  draw keys as glyphs and keep an action's controller buttons when a key is
  bound, and the stock menus step their focus as a page reads and scroll a
  settings page to it ([key glyphs and focus](../ui/key-bind-glyphs.md)). This
  does not migrate or accept a GUI either.
  Progress, 17 November: while The Awakening runs, the retained pause and its
  Load Game, Save Game and Restart Level pages take the expansion's own family
  (visual specification 1.40 to 1.45): horned, frosted bands that close in as
  the menu opens and glide between levels, blade-ended plates with the lens,
  snow and haze ([The Awakening's pause](../ui/retained-screens.md#17-november-2026-the-awakenings-pause),
  `FLOW-071`), and so do its SETTINGS page and the CONTROLS, GAME OPTIONS,
  DISPLAY and AUDIO categories. Remaining: the objectives display's frames,
  tab and list scrolling, a page scrolling out on Back, the high-contrast and
  power-saving variants, and acceptance captures.
- [ ] **UI-05 — P1, decision and qualification: resolve visual policy conflicts.**
  Reconcile SP/MP hit-marker defaults with visual specification section 14.7 and
  other recorded deviations before acceptance. Preserve editable vector framing,
  controls, symbols, 45-degree geometry and continuous motion; use bitmaps only for
  approved complex imagery. Keep stock references without adding proprietary art.
  Progress, 21 October: [register revision 19](../ui/product-requirements.md#revision-19-awakening-single-player-scope)
  preserves `FLOW-054`/`WID-034` as history and replaces their active scope with
  `FLOW-066`/`WID-038`. Awakening single-player and ordinary Quake 4 multiplayer
  obligations remain; an expansion multiplayer module is explicitly excluded.
  This resolves the stale scope clauses without accepting a GUI. The
  [hit-feedback default correction](../ui/remastered-hud.md#hit-feedback-defaults-21-october-2026)
  restores stock feedback for fresh SP/MP profiles and preserves archived opt-ins;
  four actual-map default/write/restore/reset runs pass. Optional marker artwork,
  timing and the remaining visual-policy qualification stay open.
  Progress, 1 December: [show and hide transitions](../ui/transitions.md) for
  tooltips (an 80 ms exit), choice lists (100 ms in, 80 ms out), settings and
  multiplayer-card tabs (a sequenced 220 ms slide) and Create Server's tabs; a
  mid-switch capture showed section 8's literal `page.leave` overlapping the
  pages' text, so the tabs deviate as recorded there.
- [ ] **UI-06 — P1, implementation: finish the visual authoring editor.** Build on
  DocumentEdit/history/prepared-view foundations: shell, hierarchy, property/layout/
  anchor tools, reusable components, pen/path/gradient/mask editing, timelines/state
  graphs/bindings, localization/assets, undo, conflicts and recovery. Use the same
  runtime renderer. Gate on editing a production screen and component/transition,
  undo/redo, interrupted save/recovery, reopen/package and SP/MP execution across
  multiple documents/viewports.
  Deliver the first real SYSTEM source round trip alongside UI-01, as required by
  `GATE-003`; judge the RmlUi architecture with that result and optimized cost.
  Complete the shared editor/toolkit exit at `GATE-004` before bulk corpus cutover.
- [ ] **UI-07 — P1, measured optimization and qualification: full UI performance.**
  Close retained title/pause parity and remaining fractional motion, cold compile,
  long-document, vertex-copy, mask/composition and GPU/memory costs. Ratify per-UI
  CPU/GPU budgets against HF-07 and VR-04; the inherited proposal is p95 at most
  10% and p99 at most 20% of the target frame interval per budget. Use optimized
  builds, at least 1,000 warm frames, cold/restart/resize results and 1,000-cycle
  bounded-resource checks. Keep whole-frame and isolated UI measurements separate.
  Begin with the SYSTEM/editor vertical slice; do not defer architecture/cost
  decisions until all screens have been converted.
  Progress, 20 November: [menus in motion](../ui/menu-frame-costs.md) were
  measured with their opening animations playing. The Awakening pages'
  drifting snow recompiled every frame (9.9-12.7 ms of CPU, about 2,100 draws a
  frame) and an open dialog tessellated its glow's turning mask and relaid out
  the page behind it every frame. A sliding vector now compiles at half-pixel
  phases its cache holds, many-path vectors draw as one or two geometries, each
  glow pulse turns under a GPU linear mask and a vector leaf's fade skips the
  layout pass: the Awakening pause fell to 0.24 ms and 167 draws. A shown
  toggle, slider or list no longer lays the page out every frame (GAME
  OPTIONS, DISPLAY, AUDIO at rest): its view repaints after a state change, so
  the settings pages, Awakening's included, take 0.05-0.3 ms a frame; number
  fields and scrollbars at rest do the same (Create Server 0.79 to 0.05 ms,
  Join Game 0.48 to 0.07 ms). Only an edited field or a held pointer lays out
  every frame. Open: the Awakening documents' 2.3 MB of snow and frost.
  Progress, 21 November: [event costs](../ui/event-costs.md) were measured with
  a new `--event` benchmark mode. An event copied the document's whole state
  several times (Join Game's row focus 1.5 ms, a CONTROLS tab 2.5 ms, the
  Escape card's opening 4.2 ms on a quiet machine, up to twice that under
  load) and every interaction update searched the page's property tables for
  each input branch. State tables are now shared by copies until written,
  input eligibility is read once per state and motion revision and list rows
  compare RmlUi values: those events take 0.04, 0.11 and 0.34 ms and the
  HUD's events about 0.01 ms. A motion now holds only the values written
  over its authored ones, so an animated page no longer keeps a second copy
  of them (the Escape card 15 MB less). Open: the view build's spread-out cost.
  Progress, 4 November: [moving weapon scopes](../ui/runtime-performance.md#moving-weapon-scopes-4-november-2026)
  retain local meshes for their faint animated furniture. At 1080p the isolated
  rail/nail scope CPU medians fall from 6.99/8.80 ms to 0.018/0.037 ms; continuous
  yaw, sweep, lock/unlock and resize tests bound compilation through 4K and
  portrait. Exact pixel-edge antialiasing remains on stationary reticles and
  focus masks. Whole-product GPU, idle-machine and resource-cycle gates remain.
  Progress, 22 October: [current-build measurements](../ui/runtime-performance.md#current-build-measurements-and-presetscale-reproduction-22-october-2026)
  record five 1,000-frame Vulkan samples each for title, System and SP pause.
  Title/System exceed the proposed 60 Hz CPU budget; GPU and resource-cycle
  qualification remain open. Four GL/Vulkan stock/retained title/pause runs
  retain readable text through scene scaling and preset/restart cycles, without
  reproducing #168/#169. The System route is retained in all four; its stale
  selection after an external console preset change was subsequently repaired
  under UI-01; that repair does not change these performance measurements.
  Progress, 28 October: the [renderer/device controls](../ui/performance-presets.md#rendering-backend-and-device-selection-28-october-2026)
  pass the actual SYSTEM layout matrix in twelve locales and windowed engine
  selection/restart checks on NVIDIA/Intel. This is functional and layout
  evidence only; the existing product, performance and platform gates remain.
  Progress, 3 November: the initializing screen repainted only about eight
  times a second with pauses of up to a second: a 30 Hz cap, a 10% repaint
  share that counted single slow frames in full, and loading without
  presentation hooks (the 1 s script compile). Every main-thread file read now
  offers a time-paced repaint, at up to 60 Hz within half of the time during
  the new 1.3 s entrance and a fifth after it (`FLOW-069`). Local vector meshes
  in a zoom keep their compilation while it is at most a sqrt(2) step finer
  than needed, the machined bands became solid annuli (101k to a few thousand
  vertices), the lettering holds still (a fade or group layer recompiled or
  recolored its 50k glow vertices) and the screen adds no atlas rasters, whose
  CPU raster stalled the frame. Windowed GL traces on a heavily loaded machine:
  12-22 frames, a 100-330 ms first frame and gaps up to 1.35 s before; 57-88
  frames, a 13-23 ms first frame, entrance frames of 3-19 ms and loading gaps
  of 50-150 ms after, apart from machine-wide stalls that reduced motion shows
  too. Repaints cost 0.4-0.7 s of a 2.5-3.5 s start; an idle-machine
  measurement and the GLES fallback remain.
- [ ] **UI-08 — P1, qualification and decision: final cutover.** Complete all seven
  final gates with current source-bound behavior, visual/editor/performance and
  Windows/Linux/macOS/Android-GLES evidence, including dedicated packaging. Decide
  external-mod legacy loading policy before removing temporary stock-product
  routes. Update acceptance registers only for the exact scope actually proven.
  UI-10 and UI-11 are prerequisites; currently passing checkpoint validators cannot
  record product completion.
- [ ] **UI-09 — P1, implementation and qualification: production toolkit and
  engine integration.** Close the adopted RUN/DOC/WID/RES/SUR/SAVE requirements,
  not just individual pages: general controls/components, public GUI adapter
  methods, material/movie/model/generated-image operations, world-surface output
  and input, gameplay timers, independent instances and save/restart continuity.
  Current code has six canonical control roles, five node kinds,
  partial material-image operations, bounded scalar text-fit queries and an
  explicit world-output rejection. Map each
  limitation to required semantics and extend existing working facilities rather
  than rebuilding them. Test actual SP/MP engine callers, simultaneous HUD/menu/
  world/editor contexts, failed recreation, timer/presentation-clock separation,
  restored state and exactly-once actions before bulk UI-03/UI-04 acceptance.
  Progress, 23 October: optional [button contexts](../ui/player-identity.md#contract)
  cancel held and queued actions when their subject changes, including changes
  back to the old subject. Existing buttons retain their behavior. This bounded
  facility does not close the toolkit or device/platform qualification.
  Progress, 18 October: generated RGBA8 upload/release now uses bounded shared
  storage and frame-safe retirement. Actual Rml callback/engine-adapter tests,
  1,000-cycle checks and GL/Vulkan gameplay alpha/reopen/restart captures pass;
  [implementation and evidence](../ui/runtime-spike.md#generated-image-integration-18-october-2026)
  do not close the wider toolkit or resource requirements.
  Progress, 23 October: [queued value ownership](../ui/external-settings-refresh.md)
  now checks current starting values, mixed state and choice availability before
  dispatch. Ordered pending steps still work; external changes and removed or
  disabled options reject stale proposals. Native control/page regressions pass;
  complete toolkit and exactly-once corpus qualification remain open.
  Progress, 28 October: the typed model node and native colour/depth coverage
  resolve provide actual model output rather than a decorative substitute.
  [Bounded evidence and limitations](../ui/document-format.md#model-foundation-evidence-28-october-2026)
  retain the failed fixture views, renderer-demo refusal, diagnostic-preview
  canvas issue and unqualified native lifecycle/composition cases. This does
  not accept `INV-013` or either production model preview.
  Progress, 4 November: [public binding names and text fitting](../ui/bindings.md#public-key-binding-refresh-4-november-2026)
  replace the two empty GUI adapter methods. CONTROLS declares its 49 binding
  lookups and uses the public localized refresh, preserving capture overrides.
  Text queries use the current content width and shared font runs, return whole
  UTF-8 scalars and isolate each view's metrics. Native/adapter tests and windowed
  SP/OpenGL English and MP/Vulkan French gameplay checks pass, with all 14 final
  engine captures reviewed. Existing late-precache warnings remain. This does not complete shaping,
  legacy text escapes, live IME, world output, the editor or toolkit acceptance.
  Progress, 4 November: [choice catalog contexts](../ui/player-identity.md#kick-choice-draft-and-request-identity-4-november-2026)
  extend the subject lifetime to choices independently of their selected value.
  Same-label catalog changes close the popup and cancel held or queued proposals,
  including ABA changes and restoration. The production kick choice freezes that
  catalog through dispatch. Native and GL/Vulkan gameplay checks pass; full
  toolkit and device/platform acceptance remain open.
  Progress, 13 November: [menu sounds](../ui/menu-sounds.md) now come from one
  semantic cue stream and one router instead of 78 per-request session plays.
  A device event that moves the lit control or option ticks
  (`main_menu_mouseover`), and every completed press, value cycle, list or edit
  opened or closed, and Back selects (`main_menu_selection`). There is at most
  one sound per input event, played in the session's playing world. Value
  sliders stay silent, as retail's did. In a level the settings sub-pages
  now keep the menu world playing instead of the paused game's. Native
  interaction, runtime and adapter tests pass, and device-free OpenGL engine
  checks on the title, the `airdefense1` pause and settings pages and a DM
  Welcome card log one sound per step in the right world. The single-player
  loading screen's `load_screen_ready` and `load_screen_click`, silent under
  both interfaces, now play once each from the session's continue gate.
  `MOT-006` acceptance still needs physical-device sound counters and a
  listening review.
- [x] **UI-10 — P0, investigation and implementation: refresh effective scope and
  source inventory.** Completed [retail/base/Awakening inventory](../ui/inventory-report.md):
  264/276/324 effective paths, 358 distinct source/include-bound variants, 18
  changed loose overlays and five added base paths. Historical hashes/evidence
  remain; stale inventory acceptance was invalidated and no GUI was accepted.
  The governed inventory-revision path checks added/removed/changed sources,
  include closure and exact denominator while retaining existing validator
  restrictions. Positive and negative controls pass. UI-05 owns explicit artwork/
  exception contradictions; UI-11 still owns product acceptance tooling.
- [x] **UI-11 — P1, implementation: evidence-controlled acceptance tooling.**
  `validate_product_requirements.py` deliberately freezes migration records and
  forbids new verified requirements/gates in checkpoint, revision and archive
  modes. Add a separately reviewed acceptance transition for exact requirements
  and resources, with current source/evidence bindings, complete dependencies and
  per-resource behavior/artwork proof. Retain existing modes' restrictions. Test
  stale evidence, partial conjuncts, changed sources, missing dependencies and
  unqualified resources as failures; a broad success flag must not accept a corpus.
  Milestone gates may accept their explicitly bounded exit scope while broader
  shared requirements remain partial, as specified by `GATE-003`/`GATE-004`.
  Final product acceptance still requires complete applicable requirements; check
  dependency evidence against the particular milestone being accepted.
  Progress, 23 October: the [acceptance transition](../ui/acceptance-transition.md)
  (`--acceptance`) accepts only the requirements and resources it names. Each
  one needs committed, reviewed records that prove every conjunct, constraint
  and dependency, a gate's bounded milestone scope, and per-resource behavior and
  artwork, with all of it current against the present files. Checkpoints keep
  earlier acceptance only while it is current, or withdraw it explicitly. Its 19
  fixture tests cover the failure cases above. The transition awaits its
  separate review, and nothing has been accepted with it.
  Progress, 28 October: a follow-up source review found that records did not
  have to be committed, artwork could cite only a log, and earlier acceptance
  did not recheck binary/capture artifacts. The transition now enforces those
  checks and rejects control characters in evidence paths. Twenty-four fixture
  tests pass, with archive and inventory modes retaining their restrictions.
  [Review details](../ui/acceptance-transition.md). The changed tooling still needs
  separate review before product acceptance; no requirement or resource is accepted.
  Closed, 29 November: an [independent review](../ui/acceptance-transition.md#reviews),
  made without the author's conclusions and proved on fixture repositories,
  found two ways to keep a false acceptance. A recorded acceptance record could
  be rewritten and its hash re-bound by a later checkpoint, and withdrawing a
  dependency or a resource left whatever stood on it verified. Records are now
  frozen in every audit, earlier acceptance lapses with the scope it stood on or
  a record that no longer claims it, and final gates lapse with any withdrawn
  requirement or resource. Review separation ignores spacing and character
  forms; the revision, archive and inventory audits recheck earlier acceptance;
  and an inventory revision withdraws an accepted resource whose sources
  changed, naming it with its records. 32 acceptance, 14 archive and 8 inventory
  fixtures pass, and the register passes its full checkpoint with its document
  bindings refreshed. The tooling is complete; no requirement, gate or resource
  is accepted, and each acceptance stays with the task that owns its scope.

Detailed current evidence: [menu audit](../ui/menu-audit.md),
[retained screens](../ui/retained-screens.md), [multiplayer menus](../ui/multiplayer-menus.md),
[runtime performance](../ui/runtime-performance.md), [document editing](../ui/document-editing.md),
and [settings transactions](../ui/settings-effect-execution.md).
