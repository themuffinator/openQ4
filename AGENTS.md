# openQ4 Agent Guide

This file describes project goals, rules, and upstream credits for anyone working on openQ4.

**Project Metadata**
- Name: openQ4
- Author: themuffinator
- Company: DarkMatter Productions
- Latest available release: 0.15.0 (the Multiplayer Edition)
- Withdrawn release: 0.14.0 (tag `v0.14.000`); retain historical evidence, but do not present it as an available release. Source changes after 0.15.0 are unreleased; see `docs/user/release-status.md`.
- Website: `www.darkmatter-quake.com`
- Repository: `https://github.com/themuffinator/openQ4`
- Game Sources: `src/game/` (SDK EULA), one tree for single-player and multiplayer; Awakening SP additions in `src/game/awakening/`

**Goals**
- Deliver a complete code replacement for Quake 4: a GPL-covered engine and SDK-EULA game code.
- Preserve behavior required by the shipped Quake 4 assets (base PK4s) where practical.
- Maintain full single-player and multiplayer parity with in-tree game code.
- Modernize the engine and game code while keeping stock-asset compatibility as a guiding constraint.
- Ship one game module (`game_<arch>`) that serves single-player and multiplayer, loaded in the `game_sp` or `game_mp` mode, under the one unified game directory (`baseoq4/`).
- Establish a cross-platform foundation targeting modern systems (Windows, Linux, macOS; x64 first) through SDL3 and Meson.
- Keep canonical Quake4SDK-derived game-library sources in-tree under `src/game/`, with their SDK EULA and provenance preserved.
- Keep BSE source integrated in-tree under `src/bse/` and treat it as first-party openQ4 code.

**Rules**
- Do not target compatibility with the proprietary Quake 4 game DLLs; openQ4 ships its own game modules and keeps full freedom to evolve the project.
- Treat `openQ4-game` and `openQ4-game-awakening` as archived historical references; apply all new game-library edits in this repository.
- For SDK/game-library work, edit canonical `src/game/` directly. Keep Awakening SP additive and scope campaign content/substitutions to active `q4xbase`; do not add an expansion multiplayer module.
- Keep one game tree and one game module. Do not reintroduce a second game tree, a second module or a compile-time mode switch: gate a real single-player/multiplayer difference at runtime with `gameLocal.isMultiplayer` (code that runs with a map loaded) or `gameLocal.IsMultiplayerMode()` (code that can run without one), and use `idModeCVar` for a cvar whose default differs per mode. Campaign save code and multiplayer wire code must keep their formats; see `docs/dev/unified-game-module.md`.
- Treat `src/bse/` as the canonical BSE source location.
- Build BSE into the client executable; do not reintroduce an external `openQ4-BSE_<arch>` runtime module without an explicit project decision.
- Dedicated server builds keep the disabled BSE manager path unless a change proves they genuinely need the full effect runtime.
- Keep `baseoq4/` as the single unified game directory; do not split SP/MP into separate mod folders.
- Keep repo-authored runtime overrides under `content/baseoq4/`; treat `.install/baseoq4/` as staged output rather than an editing target.
- Follow `docs/dev/source-layout.md` for directory placement and file naming: vendored code under `src/external/` or `subprojects/`, licence notices under `LICENSES/`, single lowercase words for first-level `src/` directories, and the naming family of the surrounding code. Do not rename inherited id/Raven files to a new style. `tools/tests/repository_path_portability.py` enforces the path rules.
- Prefer changes that match Quake 4 SDK expectations and shipped content behavior.
- Document significant changes in the documentation and keep `README.md` accurate.
- Use `docs/dev/roadmap.md` as the single active development plan. It is the brief index: status, priorities and one line per open task. Each category's checkpoints, acceptance conditions and evidence live in `docs/dev/roadmap/<category>.md`; record progress there, and keep the index's task lines, closed lists and counts in step (`tools/tests/roadmap_index_contract.py` checks them). Keep the index brief. Extend the stable work items and acceptance gates instead of creating parallel plans or TODO backlogs. Archived plans preserve historical scope/evidence; technical contracts and acceptance registers remain supporting references, not independent scheduling authority.
- `README.md` is the players' front door. Add to it only a short, benefit-first feature bullet or player-guide link once players can use the feature. Keep implementation progress, developer contracts, validation evidence, investigation notes and per-release detail in `docs/dev/`, `docs/user/` and the release notes, never as README prose.
- Treat release changelog maintenance as part of feature completion. User-facing curated release notes belong in `docs/dev/releases/vX.Y.Z.md`, and the manual release workflow will publish that file when it exists.
- Write release notes for end users first: lead with the visible benefit, call out any action or compatibility note the reader needs, and avoid dumping internal implementation trivia unless it materially helps the audience.
- Use `builddir/` as the standard Meson build output directory for local builds and validation. The VS Code build tasks use `builddir-perf/` (`debugoptimized`) and stage it into `.install/`, which the launch configurations run.
- Never add VS Code `preLaunchTask` entries to launch configurations; launch tasks must remain direct game launches.
- `.vscode/launch.json` is generated by `tools/debug/generate_vscode_launch.py`: edit its tables and rerun it instead of editing the JSON. Every launch pins `r_renderApi` and `ui_retained 1` (the retained RmlUi interface; only the Stock UI entries set 0) and leaves `fs_basepath` to the engine's install discovery.
- Treat `.install/` as the release-style package root; stage built binaries into `.install/` and `.install/baseoq4/`.
- Keep game-module outputs available under both `builddir/baseoq4/` (direct run) and `.install/baseoq4/` (staged package).
- Keep `.install/` focused on runtime/staged content: engine executables in `.install/`, game DLLs and staged overrides/assets in `.install/baseoq4/`.
- Do not rely on `.install/` as a linker artifact store; keep compiler/linker intermediates and development-only outputs in `builddir/`.
- MSVC import libraries (`*.lib`) are not runtime requirements for openQ4 execution; prefer keeping them in `builddir/` (or other developer artifact output), not in release-style `.install/` packages.
- Use `meson install -C builddir --no-rebuild --skip-subprojects` (via `tools/build/meson_setup.ps1`) when staging `.install/` to avoid third-party subproject installs outside the package tree.
- The multiplayer smokes qualify the staged `.install/` tree, not `builddir/`. Re-stage after every build or they measure the previous one and report the difference as a product failure; they now refuse to run against a stage older than the build, and `OPENQ4_ALLOW_STALE_RUNTIME=1` overrides that check. The same guard, which also refuses a stage with no unified `game_<arch>` module (one from before CORE-07, whose engine asks for `game-sp_<arch>`), covers `renderer_validation_matrix.py` and `renderer_gameplay_benchmark.py`.
- `tools/build/meson_setup.ps1` compiles the in-tree game sources directly; compiler inputs must not be staged from a companion checkout.
- On Windows, do not invoke raw `meson ...` from an arbitrary shell; use `tools/build/meson_setup.ps1 ...` (or run `tools/build/openq4_devcmd.cmd` first) so `cl.exe`/MSVC tools are always available.
- Prefer platform abstractions through SDL3 and avoid introducing new platform-specific dependencies in shared engine code when an SDL3 path exists.
- Keep Meson as the primary build entry point and keep dependency management through Meson subprojects.
- Treat x64 as the baseline architecture for active support while staging additional modern architectures incrementally.
- Keep credits accurate and add new attributions when incorporating upstream work.
- Localize all user-facing UI text: never introduce hardcoded display strings in GUIs/UI code when a `#str_*` lookup is possible; add/update language-table entries whenever new text is needed.
- Follow `docs/dev/ui-visual-design.md` for all UI work. The user-authorized `idtech5-ui` replacement reconstructs Quake 4 framing, controls and symbols as editable vector art, preserves the 45-degree motif, and permits bitmaps only for complex imagery. Retain stock references for fidelity; do not add extracted proprietary art to Git. Track full runtime/editor/migration completion under UI-01 through UI-11 in `docs/dev/roadmap/user-interface.md`, with detailed acceptance in `docs/dev/ui/product-requirements.json` and `docs/dev/ui/migration-manifest.json`.
- Avoid adding engine-side content files (e.g., custom material scripts) unless absolutely required for compatibility; the goal is to run with the original game assets and only openQ4 binaries (engine + game modules, plus minimal external libs).
- Any existing custom `q4base/` content is treated as an expedient bootstrap, not a long-term solution. The goal is to remove this reliance by fixing engine compatibility issues rather than shipping replacement assets.
- For investigations, reference the log file written by `logFileName` (VS Code launch uses `logs/openq4.log`), located under `fs_savepath\<gameDir>\` (e.g. `${workspaceFolder}\\.home\\baseoq4\\logs\\openq4.log`).
- For runtime validation, use mode-specific launch tasks: use the SP launch task for single-player testing and the MP launch task for multiplayer testing.
- Automated multiplayer profiles (`renderer_gameplay_benchmark.py`, `stock_asset_baseline.py`, the dedicated smokes) keep an explicit `+set ui_autoJoin 1` so clients enter gameplay without menu input. The interactive VS Code MP launch configurations instead pass `+set ui_autoJoin 0`, which is the shipped default and starts at the join screen. Always set the value explicitly; never rely on omission, because the CVar is archived.
- Do not treat main-menu startup as sufficient validation; enter in-game/map gameplay relevant to the change before concluding tests.
- For macOS testing/debugging, use the compliant Apple-hardware VM/host workflow in `docs/dev/macos-vm-testing-workflow.md` and `tools/macos/Invoke-openQ4MacOSWorkflow.ps1`. Keep macOS installer/restore-image inventory under `E:\ISO\macos\`. Do not use Windows VMware macOS unlocker/Hackintosh-style setup guides for openQ4 automation.
- Use `.tmp/` directory in repository for any temporary files required for tasks.
- Always consider cross-platform compatibility for any changes.

**.install/ Folder Layout (Staging Target)**
- `.install/` is the runtime package root used by local staging and `fs_cdpath` overlays.
- Keep executable/runtime artifacts here (for example `.install/openQ4-client_x64.exe`, `.install/openQ4-ded_x64.exe`, `.install/baseoq4/game_x64.dll`).
- Stage editable override content under `.install/baseoq4/` (for example GUI scripts in `.install/baseoq4/guis/`).
- Avoid shipping build-only linker artifacts in `.install/`; keep `*.lib` in `builddir/` unless intentionally producing a developer SDK artifact set.

**Stable Test Executable Paths**
- Reuse executable paths across runtime tests so Windows Firewall permissions remain useful. Rebuild and stage in place; do not create a new executable name or launch directory for each task, timestamp, or run.
- Use `.install/openQ4-client_x64.exe` and `.install/openQ4-ded_x64.exe` for ordinary Windows testing, with the existing mode-specific launch options. Re-stage the current build and matching runtime modules before testing.
- Isolate each test's writable configuration, saves, logs, and captures under `.tmp/<task>/` using supported filesystem options; test-data isolation must not require copying the executable.
- When a comparison, stock-only probe, architecture, or build configuration genuinely requires a separate runtime, reuse a small set of fixed project-local locations, such as `.tmp/runtime/baseline/` and `.tmp/runtime/candidate/`. Keep each executable with its matching modules, record the tested build identity, and coordinate use so another task cannot replace a runtime during a test. Retain these reusable locations across tasks; clean disposable test data separately.
- Apply the same convention when adding or updating test harnesses. Resolve recurring firewall prompts through stable launch paths; do not disable the firewall or its notifications, add broad exceptions, or modify firewall rules without the user's explicit instruction.

**Development Procedure (Correct Direction)**
1. Develop against the installed Quake 4 assets only (base PK4s), not repo `q4base/` content.
2. Prefer launching from the repo `.install/` directory so locked `fs_cdpath` targets staged openQ4 overlays; use a different working directory only when intentionally testing stock-only behavior.
3. If something is missing or broken, fix the engine/game/loader/parser rather than shipping new material/decl/shader assets.
4. If engine-side shaders are needed, prefer internal defaults or generated resources that ship with the executable.
5. Re-run Procedure 1 after each fix to verify clean initialization without custom content.

**Release Changelog Workflow**
1. Treat release-note maintenance as part of the definition of done for any shipped user-facing, packaging, compatibility, input, rendering, or platform change.
2. Keep candidate release material current in `docs/dev/release-completion.md` while work is in progress.
3. Before cutting or re-cutting a release, create or update `docs/dev/releases/vX.Y.Z.md` with polished release notes intended to be read directly by players and package users.
4. Prefer a clean Markdown structure with short sections such as `Highlights`, `Upgrade Notes`, and `Change Log`, using concise bullets that scan well on GitHub releases.
5. Write in benefit-first language: explain what changed, why it matters, and whether the reader needs to reinstall, replace files, or rebind anything.
6. Keep curated notes free of internal-only clutter such as source paths, temporary investigation details, or commit-by-commit noise unless that detail is genuinely useful to the release audience.
7. If no curated file exists, the manual release workflow falls back to the generated commit-history notes; treat that fallback as a safety net, not the preferred release presentation.

**Procedure 1 (Debug Loop)**
1. Launch using the correct mode-specific task (`SP` launch task for single-player, `MP` launch task for multiplayer).
2. Close the game after 3 seconds.
3. Read `fs_savepath\<gameDir>\logs\openq4.log` (commonly `${workspaceFolder}\\.home\\baseoq4\\logs\\openq4.log`).
4. Identify errors and warnings to resolve.
5. Resolve the errors and warnings.
6. Repeat until clean.

**Planned Review**
- Strong preference to review and reduce `q4base/` usage, file-by-file, until the engine runs cleanly without any repo content overrides.

**References (Local, Not Included In Repo)**
- Quake 4 SDK: `E:\_SOURCE\_CODE\Quake4-1.4.2-SDK`
- Quake 4 asset source: `E:\_SOURCE\_ASSETS\Q4`
- Upstream engine base (local folder name retained): `E:\_SOURCE\_CODE\Quake4Doom-master`
- Quake 4 BSE (Basic Set of Effects): `E:\_SOURCE\_CODE\Quake4BSE-master`
- Quake 4 engine decompiled (Hex-Rays): `E:\Repositories\Quake4Decompiled-main`
- Quake 4 installation (Steam, 1.4.2, includes `Quake4Ded.exe`): `E:\SteamLibrary\steamapps\common\Quake 4`

**Upstream Credits**
- [Emile Belanger (emileb)](https://github.com/emileb): original Android, SigmaTouch and GLES support; see `docs/dev/android-gles-integration.md`.
- [rebelancap](https://github.com/rebelancap): the openQ4-ios iPhone, iPad and Apple Vision Pro port, adopted under IOS-*; see `docs/dev/ios-port-integration.md`.
- Justin Marshall, including recovering and publishing Quake 4: The Awakening.
- Robert Beckebans.
- id Software.
- Raven Software.
- Ritual Entertainment, with Raven Software, for Quake 4: The Awakening.

