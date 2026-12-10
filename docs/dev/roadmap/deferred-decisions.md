# Deferred design decisions

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

These preserve uncompleted ambitions from old plans without presenting them as
promised features or retail compatibility defects. Promote a decision into a
workstream with scope, dependencies and acceptance before implementation.

## OPT decision checkpoints

**Not scored: nine deferred decisions.** Existing experiments or related systems
do not establish an accepted delivery scope for these ambitions. To advance one:

1. **Establish the need and boundaries.**
   - OPT-01/OPT-02/OPT-03 need authoritative-clock or measured rendering workloads,
     target hardware and rollback constraints; more FPS alone does not justify a
     simulation change or GPU feature.
   - OPT-04/OPT-09 need capacity, privacy, security and service-identity decisions
     before broadcast, competitive services or further Steam services are promised.
2. **Define the complete product work.**
   - OPT-05 needs objectives/scoring, networking, bots and UI together; exposing a
     gametype name is not implementation.
   - OPT-06 needs a separate Awakening content project; unreachable weapons/content
     are not a defect in the accepted integrated campaign scope.
   - OPT-07 follows retail audio qualification and requires an authored-mix policy.
   - OPT-08 needs a concrete benefit, maintenance decision and source/licence review.
3. **Select and track an increment.** Record dependencies, exclusions, implementation
   and acceptance under a stable work item in this roadmap before assigning a
   completion estimate. Until then, no OPT item blocks an unrelated supported release.

| ID | Deferred scope and prerequisites |
| --- | --- |
| OPT-01 | Higher authoritative simulation rates: separate physics/script/prediction/demo/content design after HF-01 through HF-07; do not change tick rate to claim higher FPS. |
| OPT-02 | GPU skinning promotion for animation-heavy content: batch GL dispatches, persist source buffers, add precomputed per-joint vertex bounding radii (eliminating redundant CPU `TransformVertsNew` bounds skinning when `r_gpuSkinning 1` is active, coordinated with `CORE-15`), and prove benefit. Current stock workloads did not justify default promotion. |
| OPT-03 | Sparse/virtual textures, hardware tessellation/runtime displacement (which, if promoted beyond REN-14, must run matching displacement in shadow caster passes so silhouettes stay aligned with lit geometry), broad GPU-driven/async-compute work, background shader compilation and raster world-space GI: require measured need, target content/hardware and classic rollback. Ray-traced shadows, reflections, indirect light and path tracing moved to RT-01 through RT-07 on 15 November 2026; shadowed volumetrics moved to REN-09, and HDR10/scRGB output to VK-08, on 21 November 2026. |
| OPT-04 | Live relay/delayed broadcast, multi-POV/multi-window audio and web/brackets: separate security, capacity, backpressure and reconnect designs. Forced client screenshots remain rejected. Demo compression and export moved to MP-23/MP-22 and persistent identity to MP-17 on 15 November 2026. |
| OPT-05 | Overload/Harvester/Domination/Attack and Defend: keep unavailable until authoritative objectives/scoring, networking, bots and UI exist. Race remains outside accepted scope; rulesets, modifiers and presets moved to MP-11/MP-14 on 15 November 2026. |
| OPT-06 | Awakening's unreachable grapple/concussion/tether/gravgun/compass content: explicit content-completion project, not a blocker for the integrated SP campaign. No expansion multiplayer module. |
| OPT-07 | HDR audio, declarative multi-group audio ducking (multi-layer fade-in/hold/fade-out per sound shader group), geometric obstruction and reverb editing: optional authored-mix changes after retail audio qualification. |
| OPT-08 | Additional idTech titles, wholesale SP/MP source unification, broad third-party feature ports and extra cosmetic color syntax: require a product/maintenance decision, source/license review and concrete benefit; the old TODO is not an implementation mandate. |
| OPT-09 | Further Steam services beyond STEAM-02 through STEAM-05: lobbies and matchmaking, Steam relay/NAT traversal, Workshop mod distribution, Steam Cloud saves, achievements and stats, and Steam avatars in scoreboards (which needs a Steam ID exchange and its own privacy design). Each depends on the STEAM-01 app identity, and several need app-owner configuration. |
