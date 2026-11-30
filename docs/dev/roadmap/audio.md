# Audio and voice

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [audio implementation and remaining limits](../audio-modernization.md),
[retail reverb](../retail-audio-reverb.md), [networking guide](../../user/multiplayer-networking.md).

## AUD completion checkpoints

**Estimate: 80%; 0/7 tasks closed.** Open checkboxes here predominantly reflect
qualification debt rather than missing core implementations. However, mobile
memory bounds are substantive outstanding scope, not automatically satisfied by
a listening pass. Subtitles now cover nearly every campaign line from installed data
(lip-sync transcripts, helmet-radio copies and shader script lines); caption
packs, which openQ4 supports but does not ship, correct or translate them, and
the non-verbal remainder is marked for players rather than counted as covered.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| AUD-01 — Partial | 54 emitter/OpenAL distance measurements validate current map-unit curves; no speculative unit conversion needed. A rendered retail/openQ4 comparison harness is implemented; openQ4's rendered half follows the authored curve within 0.6 dB and is silent at and beyond the maximum. | One focused run of the retail half (retail mutes itself while unfocused) passing the comparison. |
| AUD-02 — Partial | Simulated endpoint recovery, scene-clock save/load repair, Linux checks and repeated-map audio residency evidence exist. | Physical endpoint loss/hotplug, audible pause/cinematics, long sessions and target-OS breadth including macOS. |
| AUD-03 — Partial | Aggregate payload budgets/backpressure, bounded compressed streaming, recycled-source fix and exactly-once low-memory trim implemented; Windows/Linux measurements recorded. Android notices are answered in the background at their `onTrimMemory` level, per-device-class payload/decode/stream budgets and provider allowances are declared and reported, and the Android emulator qualifies a mid-load background trim, foreground trims, time scale and save/restore. Engineering complete. | Physical phones only: a genuine low-memory `onTrimMemory` on a 4 GiB-or-less phone and a larger one, provider memory there under the silent baseline, loading time at the phone decode budget, thermal behavior (AND-02 sustain) and device breadth beyond the Galaxy S25. |
| AUD-04 — Partial | Center routing, HRTF/stereo fallback, live layout changes and mod wet-send rolloff measured with loopback audio; real-device harness passes on real stereo endpoints, including a forced layout and a mid-line device switch. | Run `audio_surround_endpoint.py` on a real 5.1/7.1 endpoint and listen on speakers; preserve positional mix and stock zero-rolloff behavior. |
| AUD-05 — Partial | Consent/PTT/capture pipeline, codec/transport/moderation and bounded playback pass multi-process Windows/Linux and clock/loss tests. | Physical microphone/capture hotplug, independent-machine clocks and OS/device breadth. Existing 1:59:29 run is not a two-hour pass; cancelled rerun is not silently reinstated. |
| AUD-06 — Partial | Localized dialogue gain, complete installed-reference routing audit, extensive scripted-scene mute/save checks and a 42-map progression sweep with fights (1,052 kills, no mute leak) exist. | Ordered human play, including `walker` past the step where the probe player dies, and physical listening/device checks; retain effects/music separation. |
| AUD-07 — Partial | Implementation complete: playback-driven captions, fallback/mapping policy, authored caption-pack declarations, an optional marker for untranscribed speech, a reading hold after a line ends, portrait overlap, real save/load checks and the fight-gated scene corpus (1,546 distinct lines across retained reports, no untranscribed cue). | Qualification only: ordered human play and physical stereo-HUD readability. Installed text is English only. Lines without a lip-sync transcript show their shader's script line, and helmet-radio copies their dry line's transcript (#221); only non-verbal sounds show the marker unless a caption pack supplies text. The multiplayer announcer is never captioned (`SSF_NO_CAPTION`, set by its playback), not even with a marker or its shader's script line. |

## AUD task evidence and acceptance

- [ ] **AUD-01 — P1, investigation and qualification: retail distance semantics.**
  Audit listener/source radius and authored range units against retail audible
  fixtures and distance curves before changing attenuation defaults. Both
  `DOOM_TO_METERS` and `METERS_TO_DOOM` in `src/sound/sound.h` are currently 1.0;
  the older audio report's unit-mismatch explanation is not an established current
  defect. Reconcile that report with measured source/listener behavior rather than
  applying a speculative 39.37 conversion. Preserve the authored mix and already
  implemented spatial/HRTF/EFX/reverb behavior.
  Progress, 20 October: the [current distance audit](../audio-modernization.md#current-distance-audit-20-october-2026)
  passes 54 actual emitter/OpenAL measurements across three original shaders,
  with default linear and optional quadratic curves. Source/listener coordinates
  and radii remain in map units; OpenAL rolloff is zero and does not double the
  engine curve. The failed initial harness calibration is preserved. Defaults
  remain unchanged; physical audibility is still pending.
  October 21: the mod wet-path reference-distance defect is isolated and measured
  under AUD-04; no change was made to dry attenuation or either unit macro.
  October 22 audit: the remaining gate is human listening on real speakers or
  headphones against retail. The measured distance-curve audit is complete;
  keep this item open until that listening pass is recorded.
  November 13: the listening pass becomes a measured comparison of what each
  game renders. `sound_distance_retail_compare.py` runs retail 1.4.2 and openQ4
  on the same three shaders, nine distances and two passes, and writes each mix
  to a WAV through OpenAL Soft. Nothing plays aloud. openQ4 must follow retail and
  the authored curve within 1 dB beyond the minimum distance (2 dB inside it, where
  retail's OpenAL path keeps a point source), and both must be silent at and beyond
  the maximum. Retail's OpenAL output is a fair reference: 1.4.2 sets rolloff 0 and
  sends its shared channel volume as the gain. The listener sits in Hangar 1's
  portal-sky room, with the four map sounds that reach it removed. The openQ4 half
  passes (within 0.6 dB, silent at and beyond the maximum). Retail selects no sound
  world while it is not the active application, and faking focus would be
  synthetic input. The retail half therefore waits for a person to focus its window,
  and it has not run focused yet. Close this item when it passes.
  [Rendered comparison](../audio-modernization.md#rendered-retail-comparison-13-november-2026).
  November 27, rendered spectrum: a player reported dull, low-quality sounds.
  Known signals played through the mixer showed the 11th order sinc that
  `s_resampler auto` chose cutting 22.05 kHz sounds by 9 dB at 8 kHz and 18 dB at
  9 kHz. `auto` now picks the 23rd order sinc (-0.2 dB and -3.8 dB), and
  `sound_resampler.py` pins the choice and its response on the OpenAL library.
  The dry path, reverb, air absorption and limiter measured clean. Retail's
  mixer repeated samples, which is brighter and adds images; the levels above
  do not compare that, and the focused retail run still decides this item.
  `s_retailUpsampling 1` now does the same repetition for players who want it
  (off by default); its droop and images match repetition within 0.5 dB in the
  engine, for resident and streamed sounds.
  [Fidelity audit](../audio-modernization.md#resampler-passband-and-a-fidelity-audit-november-27).
- [ ] **AUD-02 — P1, qualification: physical device and timing lifecycle.** Test
  default/selected endpoint loss and return, hotplug, pause/resume/slow motion,
  cinematics, map/restart and long sessions on target OSes. Verify audible output,
  not just backend initialization; include physical Arena pause/resume after its
  game-audio clock ownership correction.
  October 22 audit: the remaining gates require physical devices and target-OS
  audible-output checks. Counted API recovery tests and the long local voice
  session support those checks but do not replace them.
  October 23: a lost or reopened output no longer ends the one-shot sounds it
  stopped. Dialogue and effects restart at the scene clock with loops and queues,
  no voices are allocated while the endpoint is gone, and a line paused across
  the change resumes in place instead of from its first sample. A simulated
  outage (`s_testDeviceInterruption`) qualifies this path in stock gameplay;
  physical endpoint loss, hotplug and OS breadth remain the gate.
  [Output recovery evidence](../audio-voice-evidence.md#output-recovery-layout-changes-and-memory-pressure-23-october-2026).
  October 24: the output-recovery, subtitle and scene harnesses pass on Linux x64.
  That is Ubuntu 24.04 under WSL2 with Mesa llvmpipe and the system OpenAL Soft 1.23.1,
  covering output loss, paused resume, live layout and HRTF resets and both stream
  fixtures. A long session replays six maps' openings three times in one client
  with flat audio residency, voices and stream reservations. Physical devices,
  hotplug, macOS and other distributions remain the gate.
  [Linux and long-session evidence](../audio-voice-evidence.md#linux-voice-output-loss-and-long-sessions-24-october-2026).
  October 24, second round: loading a saved game no longer moves every restored sound
  forward by the load time. The sound clock advances once per mixed frame and none is
  mixed during a load, so the session's pause and unpause read the same stale time;
  pausing now refreshes it, and reading a saved sound state pauses the world until the
  map change completes. Restored captions now resume 0.4–1.0 s after their saved point
  across a 500 ms wait, where they had resumed 1.4–3.6 s later. The subtitle and
  Awakening dialogue harnesses had saved inside opening cinematics, which refuse saves,
  so their earlier save/restore passes were vacuous; both now check a real save and
  load. No Apple host is available for macOS. Physical devices, hotplug, macOS and
  other distributions remain the gate.
  [Save and load evidence](../audio-voice-evidence.md#real-saves-in-the-subtitle-and-dialogue-harnesses).
  October 25: Linux builds of main crashed before `main` (the multiview demo's
  constructor reset a cvar not yet constructed under GCC's link order); fixed. A real
  save and load then passes on Linux with Dialogue Volume and subtitles intact, once the
  test build carries main's build number: a short exported history had made it misread
  its own saves, which an earlier note here took for a Linux defect. The Arena
  pause/resume harness also passes on Linux (won and lost matches; the game world's clock
  holds through each pause). Hearing it on Linux remains a listening check.
  [Linux evidence](../audio-voice-evidence.md#saves-on-linux).
- [ ] **AUD-03 — P2, implementation and qualification: bounded decode and compressed
  streaming.** Byte-budget admission, backpressure and bounded compressed streaming
  are implemented as recorded below, replacing the earlier job-count-only bound.
  Qualify compressed input, pending/retained PCM, uploaded OpenAL buffers and
  provider/process overhead together on remaining devices, including Android
  low-memory/map-cancel cases. Preserve leadin/loop, seek/save restore, pause/time
  scale, underrun and cancellation behavior. Desktop/synthetic notice tests do
  not qualify mobile memory pressure. Android's required memory bound keeps its
  own exit rather than depending on unrelated optional streaming expansion.
  October 21: compressed input, fixed decoder arenas and pending Vorbis PCM
  have a 64 MiB admission budget with backpressure and cancellation accounting.
  Ogg tracks above 512 KiB decoded size now stream from the VFS/PK4 through
  fixed input/decoder buffers and bounded PCM queues, with a separate
  32 MiB active-stream reservation limit. PCM/seek/overlap/loop tests and stock/
  Awakening gameplay at a 16 MiB decode budget pass pause, time scale, restart,
  save/load and gain checks without rejected tracks. `listSounds` reports sample,
  envelope, pending decoder and stream costs. A joint 256 MiB managed-payload
  budget now admits CPU/OpenAL data, envelopes, decoder arenas and conservative
  queues together, including WAV/ADPCM and bounded two-pass RoQ loading.
  Stock/Awakening tests pass at 192 MiB; deliberate exhaustion retains active
  audio, refuses new data without caching beeps, retries after budget recovery
  and survives repeated restart without reservation growth. Metadata/provider
  process memory, lengthless streaming, loading-performance, Android low-memory
  callbacks and device breadth remain open.
  [Implementation and evidence](../audio-voice-evidence.md#aggregate-payload-admission).
  The October 22 queue correction retains about one second of audio within the
  same reserved bytes. This item still includes automated and implementation
  work as well as physical/mobile qualification; it is not a listening-only gate.
  October 23: an operating-system low-memory notice (`SDL_EVENT_LOW_MEMORY`)
  now frees earlier levels' samples, CPU copies OpenAL also holds and this
  level's samples idle for `s_trimIdleSeconds`, never anything a channel uses;
  freed samples reload when played. Ogg files without usable length metadata
  now stream, counted by their envelope pass and seeking sample-exactly through
  a small stb_vorbis extension; the one-hour streamed-track limit is gone, and
  the envelope pass runs on job workers during level loads. A notice from a real
  Android/iOS device, provider/process memory and device breadth remain open.
  [Memory and streaming evidence](../audio-voice-evidence.md#output-recovery-layout-changes-and-memory-pressure-23-october-2026).
  October 23, second round: a streamed track started on a recycled voice never
  played, because OpenAL counts buffers queued on a stopped source as already
  processed. Once the voice pool had cycled, music, long lines and late ambience
  loops started and stopped every frame. Flushed sources now rewind, and a
  production queue test covers the case. A sweep of every stock and Awakening map's
  opening finds streams playing on recycled voices and records each level's
  residency: at most 193.8 and 242.1 MiB after an opening, with a managed-payload
  peak of 255.7 MiB under the 256 MiB budget and no refusals. Device and mobile budgets
  remain open.
  [Scene and residency evidence](../audio-voice-evidence.md#authored-scenes-centred-reverb-and-portrait-captions-23-october-2026).
  October 24: replaying six maps' openings three times in one client leaves each
  map's residency flat, within 83 KiB of its first pass, with voices and stream
  reservations unchanged. On Linux the trim, both stream fixtures and recycled-voice
  streams pass as on Windows.
  October 24, second round: `listSounds` reports the process's private and resident
  memory on Windows, Linux/Android and macOS, and `audio_scene_audit.py
  --silent-baseline` compares each opening with a run under `s_noSound 1`. In two pairs
  of runs over six stock openings on Windows, audio adds 116–207 MiB of private memory,
  and at most 60 MiB of it lies outside the managed payloads (provider mixer, effects
  and device buffers, metadata); the rest of the process varied by up to 76 MiB between
  runs, so that overhead is bounded rather than measured exactly. Real Android/iOS
  low-memory notices, device and mobile budgets and provider memory on those devices
  remain open.
  [Process memory evidence](../audio-voice-evidence.md#process-memory).
  October 25: `testLowMemoryNotice` pushes the operating system's low-memory event
  through SDL's queue and event watchers, and the output-recovery harness now trims
  through it on Windows and Linux. That found every notice trimmed twice (the watcher's
  pending pass and then the queued event); one notice now trims once. A notice from a
  real Android or iOS device remains open: the Android emulator set-up used for the port
  was removed with its worktree, and restoring it needs a download approved by the user.
  [Low-memory notice evidence](../audio-voice-evidence.md#the-operating-systems-low-memory-notice).
  November 3: running PCM and stream-envelope jobs now observe cancellation between
  codec blocks instead of decoding the entire track before releasing it. A retained
  cancelled job resumes at its cursor; discarded jobs keep reservations until joined.
  Low-memory trims no longer finish/upload every pending sample, and level-end and
  admission reclamation discard stale jobs before joining retained work. Real-worker
  cancellation and production trim/reclaim/load-finalization tests cover both paths.
  The scene audit now records map-load phases, sound finalization, decode mode and
  byte budgets, with signed sound-on/off load-time comparisons. This supplies the
  loading-performance measurement path; target-device budgets and real mobile
  low-memory notices remain open.
  [Cancellation and loading evidence](../audio-voice-evidence.md#decode-cancellation-and-loading-measurements-3-november-2026).
  November 5: HF-07's long-frame attribution found streamed voices opening,
  seeking and decoding on the main thread: 7.4 ms per start on average over
  four stock openings, and up to 105 ms. Each stream block now decodes on a job
  worker (`s_asyncStreamDecode`, default 1). The main thread keeps admission,
  the VFS open and OpenAL. A pending block keeps its voice alive. A voice
  stopped meanwhile cancels and parks its stream without waiting, and
  `s_restart` and shutdown join what is parked. Native tests run the
  production stream and voice queue against a deferring job system. With
  workers on, airdefense1 rotations show no Vorbis work on the main thread;
  with them off, the control does. Scene audits of four stock openings play
  the same streams in both modes. A start is now heard one to two frames late
  at the same position. Device and mobile qualification remain open.
  [Stream start evidence](../presentation-owners.md#streamed-sound-starts-off-the-main-thread-5-november-2026).
  November 23: one block per job refilled one queue buffer per frame, so frames
  over a third of a second starved streams, and a stream restarted after an
  output change underran at once; the C2 qualification run, on a saturated
  machine, failed `audio_output_recovery_runtime.py` that way. A stream now
  decodes three blocks ahead and a frame refills every played-out buffer; the
  harness takes scene time at the probe, measures loudness over the audible span
  and fails runs whose frames lag (`frames_kept_pace`). 0.15.0 and this change
  pass every check on a quiet machine; at 2 fps only this change keeps streams
  playing.
  [Evidence](../audio-voice-evidence.md#streams-across-long-frames-and-output-changes-23-november-2026).
  November 28: a real Android notice reached the trim, but one sent while the app
  was in the background waited for its return, because SDL's pump blocks the engine
  thread there; those are the notices Android sends before it ends a process. The
  watcher now answers a notice on the engine thread at once. The activity hands its
  `onTrimMemory` level to the engine, which SDL's event drops: a trip to the home
  screen (`UI_HIDDEN`) frees only earlier levels' samples, `RUNNING_LOW` and
  `BACKGROUND` also this level's idle ones, and `RUNNING_CRITICAL`, `MODERATE` and
  `COMPLETE` every sample no channel uses. Budgets are declared per device class
  (`SoundMemoryClass.h`): desktops keep 256/64/32 MiB of payloads, decode and
  streams; phones above 4 GiB keep 256 MiB of payloads with 48 MiB of decode; phones
  with 4 GiB or less get 192, 48 and 24 MiB; each class declares a provider
  allowance (64 or 48 MiB), which the silent-baseline scene audit now checks. The
  budget cvars default to 0 (the class) and `listSounds` reports class and budgets.
  The payload bound holds without streaming. On the API 35 emulator (3,919 MiB, the
  constrained class), `android_emulator_smoke.py --mode memory` passes all 17 checks
  with Android's own notices: `RUNNING_CRITICAL` in play freed 532 idle samples
  (46 MiB, and 48 MiB of process memory) while every voice and stream played on;
  during a cold level load in the background, `UI_HIDDEN` and `COMPLETE` were
  answered before the return and kept the loading level; half time scale halved
  every voice's pitch; a save restored after the trims with streams resuming;
  nothing was refused. Only physical
  phones remain: a genuine low-memory `onTrimMemory` (not `am send-trim-memory`) on a
  phone with 4 GiB or less and on a larger one, their provider memory under the silent
  baseline, loading time at the phone decode budget, AND-02's sustain phase for
  thermal behavior, and devices beyond the Galaxy S25.
  [Evidence](../audio-voice-evidence.md#android-memory-notices-and-device-budgets-28-november-2026).
- [ ] **AUD-04 — P2, implementation and qualification: surround and mod reverb.**
  Resolve `SSF_CENTER`/VO placement on 5.1 with stereo/HRTF fallback and nonzero mod
  room-rolloff unit handling. Keep stock zero-rolloff behavior intact.
  October 21: mod rolloff is repaired and measured using OpenAL loopback audio;
  stock zero rolloff and the dry mix are unchanged. Mono global/radio dialogue
  and explicit `SSF_CENTER` sounds now use bounded direct 5.1 buffers on a
  centre-capable output. Positional NPC speech retains its direction. Loopback
  tests (26 checks) measure exclusive centre placement, the configured VO
  fraction and silent LFE on 5.1, 6.1 and 7.1 outputs, plus identical stereo,
  quad and HRTF fallback PCM; stock compressed and Awakening PCM
  gameplay pass pause, time scale, restart and restore. Physical surround
  devices, output-layout transitions and positional mod wet sends remain open.
  [Centre evidence](../audio-voice-evidence.md#centre-channel-placement).
  October 23: speaker-layout, HRTF and limiter changes reset the open device in
  place instead of reloading every sample, and playing voices re-route at their
  scene clock when the output gains or loses a centre speaker, including after
  a reopen onto another endpoint. Stock gameplay qualifies live 5.1, stereo and
  HRTF transitions on rendered output. Physical surround devices and positional
  mod wet sends remain open; stock content has no centred positional sound.
  October 23, second round: OpenAL applies no distance attenuation to the direct
  5.1 channels of a centre-routed voice, so a mod reverb's room rolloff never
  reached its sends. The engine now applies it. On OpenAL loopback, those sends
  now fall off exactly as a mono source's do (half at twice the minimum
  distance, a quarter at four times) with standard and EAX reverb, and stock
  presets are unchanged. Physical surround devices remain open.
  November 13: `audio_surround_endpoint.py` qualifies placement and transitions
  on real output devices: stock gameplay through WASAPI (or PulseAudio/PipeWire),
  measured from each device's own loopback in its own layout, with no wave
  writer. On two real stereo endpoints all 19 checks pass. The automatic layout
  matches the device, dialogue stays balanced and positional sound follows its
  side. A forced 5.1 that the stereo device refused leaves the line un-routed
  and audible. A switch between devices mid-line reopens in place, silences the
  old device and plays on the new one within 40 ms of the scene clock. The
  centre branch checks exclusive centre dialogue and a silent LFE, but no
  centre-capable device was available, so it ran only on synthetic data. The
  remaining gate is one run of that harness on a 5.1/7.1 endpoint, plus
  listening on speakers; real endpoint loss and hotplug stay with AUD-02.
  [Real-endpoint evidence](../audio-voice-evidence.md#real-playback-endpoints-13-november-2026).
  November 27: OpenAL Soft's built-in HRTF measures -7 dB at 125 Hz and a 15 dB
  notch at 8 kHz on positional sounds, and `s_openALHRTF 0` lets the runtime
  turn it on for any endpoint Windows calls headphones. HRTF is opt-in now:
  the default is 1 (off), and an archived 0 moves to it once. Fresh, archived
  and chosen profiles are checked in hidden launches, and this machine's
  headphone-labelled endpoint reports HRTF disabled by default. A VR headset
  session asks for HRTF by itself (`vr_hrtf`, on by default) and gives the
  desktop its choice back five seconds after it stops; the OpenXR test runtime
  run and `sound_vr_hrtf.py` cover it. Its row, Headset 3D Audio, is on the
  Virtual Reality tab of the retained and the stock Game Options in all 12
  languages. Open: listening on a real headset.
  [Fidelity audit](../audio-modernization.md#resampler-passband-and-a-fidelity-audit-november-27).
- [ ] **AUD-05 — P1, implementation: functional multiplayer voice.** Capture,
  codec, transport and playback are implemented with explicit microphone consent,
  push-to-talk, local-only testing, connection-scoped mute, server moderation and
  existing recipient policy. The versioned 8 kHz mu-law path uses independent
  unreliable 20 ms frames, 80 ms capture/playback rings, late/duplicate/rate
  rejection and a server mailbox flushed after snapshots without retry backlog.
  October 21: Windows listen and dedicated servers with three real client
  processes pass bidirectional rendered-tone playback, volume, real-time pitch,
  mute/receive/moderation, restart, reconnect/slot reuse, loss/reorder, delayed
  frame rejection and congestion recovery. At 2,000 B/s voice yields while
  snapshots continue. Capture fault/lifecycle tests execute production code
  without a microphone. The real settings adapter and SDL dummy callback path
  also pass local-only testing, tab-exit closure and consent revocation, with
  inspected retained and Classic engine screenshots. Voice admission now tracks
  sender clock drift with a bounded slew (at most 2 ms per second of accepted
  traffic), and a simulated 24-hour drift/jitter/loss test passes. Physical
  capture, endpoint hotplug, independent-machine clock drift and OS/device
  breadth remain open; retain these qualification gates.
  October 22: the saved dedicated-server/two-client session reports 7,168.9 s
  (1:59:29), with all 120 intervals passing, continued admission after reconnect,
  bounded queues and rejected delayed backlog. Its old duration check allowed
  one missing interval, so this is long-session evidence, not a full two-hour
  pass. The harness now measures through the requested endpoint and excludes
  shutdown time. The requested two-hour rerun was cancelled at the user's
  direction; it is not required to record the useful existing evidence honestly.
  [Session evidence and limits](../audio-voice-evidence.md#long-session-voice-evidence-22-october-2026).
  [Implementation and evidence](../audio-voice-evidence.md#multiplayer-voice).
  October 24: voice playback follows an output loss like every other source.
  Frames are dropped while the endpoint is gone instead of being queued late, and
  playback starts again with the next frame after it returns. A simulated outage
  during the local test qualifies this with the real settings adapter. Physical
  capture and playback endpoints remain open.
  [Voice output-loss evidence](../audio-voice-evidence.md#voice-chat-across-output-loss).
  October 24, second round: voice chat passes on Linux x64 (Ubuntu 24.04 under WSL2,
  OpenAL Soft 1.23.1): all 20 checks against a listen server and against the
  dedicated server, each with three real client processes, covering both directions,
  mute, volume, pitch, moderation, restart, loss and reorder, congestion and
  reconnect. Software rendering could not keep the clients above the 50 Hz voice
  cadence, so the runs use WSL's GPU paravirtualization. Physical capture and playback
  devices, independent machines and their clock drift, and other systems remain open.
  [Linux voice evidence](../audio-voice-evidence.md#linux-voice-chat).
  October 25: `s_voiceTestClockRate` (test only) runs a sender's voice clock fast or slow,
  and `voice_chat_runtime.py` drives the peer 0.1% slow and then 0.1% fast through 10 s
  of speech each: the host's admission baseline follows it up and down and rejects no
  frame. On Linux x64 all 22 checks pass through a listen server and the dedicated
  server; the baseline rose 8–9 ms and fell 7–10 ms over about 10 s each, rejecting
  nothing. Separate machines with their own clocks remain open.
  [Drift evidence](../audio-voice-evidence.md#voice-clock-drift-between-real-peers).
  November 4: switching between the local microphone test and push-to-talk now
  closes the previous capture stream before reopening, discarding its resampler,
  queued audio and partial frame. Buffered test audio can no longer become network
  speech when push-to-talk is already held on test exit. Incomplete frames also
  expire after 120 ms instead of gaining a fresh timestamp after a callback stall.
  Production regressions cover both reproduced failures, reopening failure and
  clock wrap; the peer harness adds an optional SDL dummy-input local-test pass.
  Packet-clock diagnostics separate the injected sender drift from network jitter
  while retaining delivery, rejection and added-latency checks.
  Windows listen and dedicated peers each pass all 31 checks with dummy capture;
  the native production capture regressions pass on Windows and Linux.
  Physical microphones, hotplug, independent-machine clocks and target-OS breadth
  remain open. [Capture evidence](../audio-voice-evidence.md#local-test-isolation-and-partial-capture-age-4-november-2026).
- [ ] **AUD-06 — P2, implementation and qualification: independent dialogue volume.**
  Address [#187](https://github.com/themuffinator/openQ4/issues/187) with a localized,
  persistent spoken-dialogue control in UI-01. Inventory actual dialogue routing
  across NPC speech, radio/comms, cinematics, scripted/BSE sources and Awakening;
  do not assume one channel or the multiplayer voice-chat CVar covers them all.
  Keep master/effects/music controls and authored distance/reverb behavior coherent.
  Qualify overlapping speech, mute, pause, save/restore, locale fallback and device
  changes, including proving that the control does not mute unrelated weapon audio.
  October 21: the localized archived control and central playback routing are
  implemented. Stock/Awakening gameplay tests cover overlapping speech/effect
  fixtures, mute, pause, time scale, restart, save/load and Turkish text with
  English audio fallback. Complete authored NPC/script/BSE/cinematic scene and
  physical device coverage remains open. [Evidence](../audio-voice-evidence.md).
  October 23: an installed-asset routing audit classifies every reference to a
  speech shader with the production classifier. All 3,672 stock and 5,153
  Awakening-layer speech shaders are dialogue by sample path. Their 3,495 and
  4,912 references in NPC lip-sync keys, definitions, maps and scripts all
  follow the control, and no effect or GUI references one. Audible scene and
  device coverage remains open.
  [Routing audit](../audio-voice-evidence.md#dialogue-routing-audit).
  October 23, second round: `s_logSpeech` and `audio_scene_audit.py` check speech
  as it plays. The first 30 s of all 29 stock and 13 Awakening maps, cinematics
  included, start 148 dialogue lines. No declared or flagged speech misses the
  control, and muting it silenced every dialogue voice in 378 probes while effects
  continued. Dialogue Volume also holds through a simulated output loss and in-place
  HRTF resets. Scenes past each opening, which need player input, and physical
  devices remain open.
  October 24, second round: `audio_scene_audit.py --walk` reaches the scripted scenes
  past each opening without input. It fires every entity whose script makes a
  character speak, and every radio chatter, in authored order, leaving out anything
  that ends the level. In all 29 stock and 13 Awakening maps, 689 triggers start 1,326
  dialogue lines, 1,050 of them distinct; no declared speech missed the control and no
  dialogue played while muted in 941 probes, with effects continuing. Dialogue
  Volume's 0.6 now also holds across a real Awakening save and load. Scenes play out
  of their gameplay order, so this is routing coverage, not a playthrough; physical
  devices remain open.
  [Scripted-scene evidence](../audio-voice-evidence.md#scripted-scenes).
  October 25: with 90 s for each map's last conversations, the walk starts 1,766
  dialogue lines across both campaigns and silences every dialogue voice in 1,949 muted
  probes while effects continue; Dialogue Volume's 0.6 holds across a real save and load
  on Windows and Linux. Lines that wait on the player moving or fighting, and physical
  devices, remain open.
  October 26: the progression audit now distinguishes dialogue from effects that
  reuse the same sample by joining each audible source to its current channel.
  Candidate contact triggers exclude non-player/activation-only cases, and level-end
  targets are suppressed in disposable sessions so nearby or delayed exits cannot
  invalidate the scene chain. The previous run's three failed chains are retained
  as failures. Attempts and missing entities remain explicit; these probes do not
  replace an ordered playthrough or physical listening.
  [Progression-audit evidence](../audio-voice-evidence.md#progression-audit-recovery-26-october-2026).
  November 6: the progression audit now fights. `openq4_killHostiles` kills the AI
  fighting the player through ordinary damage halfway through each step, so the
  conversations scripts hold until a fight is won run too. All 42 maps ran
  (1,967 steps, 1,052 kills): 1,418 dialogue starts, no mute leak in 2,681 muted
  probes, effects continuing, and 88 lines no earlier report reached. The sweep
  found a level-ending defect inherited from the SDK, now fixed: a full client
  entity table turned a refused debris piece into a fatal "cannot load collision
  model" error (`airdefense2`'s second trench). The `teleport` cheat now moves a
  driver's vehicle with it, which completes `m07_race`; the probe player still
  dies at `walker`'s step 11 (on foot, cause not identified), so its later steps
  remain uncovered.
  This is still not an ordered playthrough; physical devices remain open.
  [Fight evidence](../audio-voice-evidence.md#fights-in-the-progression-audit-6-november-2026).
- [ ] **AUD-07 — P1, decision, implementation and qualification: dialogue subtitles.**
  Address [#186](https://github.com/themuffinator/openQ4/issues/186) with UI-02/UI-04.
  Inventory dialogue-to-text/localization data available from installed assets and
  define licensed authored mappings for gaps; do not add extracted proprietary
  transcripts to the repository. Drive cues from actual voice playback, covering
  interruption, overlapping/radio speech, pause/time scale, save/restore and locale
  fallback. Provide readable scaling, contrast/background, speaker identification
  where available and persistent controls. Qualify SP/Awakening scenes and stereo
  HUD placement; distinguish subtitles from optional full sound-effect captions.
  Missing transcript coverage must remain explicit rather than counted as complete.
  October 21: installed-asset inventories identify 2,268 same-name lip-sync/text
  mappings among 3,672 stock speech candidates, and 1,512 among 1,584 Awakening
  candidates. Reports retain identifiers and localization keys, not transcripts.
  The playback-driven overlay now uses verified single-variant shader or full
  sample-path lip-sync text. Localized, archived enable/size/background/speaker
  controls work in both UI modes. Stock and Awakening runtime tests pass muted
  audio, interruption/overlap, pause/time scale, restart, save/restore and English
  text fallback under Turkish. Pagination and native layout checks pass; missing
  transcripts are skipped. Portrait Awakening title-card collisions, the full
  scene/locale corpus and physical stereo-HUD qualification remain open.
  [Subtitle evidence and mapping policy](../audio-voice-evidence.md#dialogue-subtitles).
  October 23: the inventory reports per-language transcript coverage. The Steam
  install's 2,268 mapped lines exist only in English tables; its French,
  Italian and Spanish tables carry no lip-sync text. Awakening's 1,512 lines are
  literal English declarations. Other menu languages therefore show English
  captions, which the player guide now states.
  October 23, second round: on screens narrower than 4:3, cinematic captions now
  hang below the cinematic artwork when two lines fit there, clear of Awakening's
  title text (visual specification 1.25; captures inspected). A lipSync default the
  game makes up for an undeclared name no longer hides a sample-path transcript.
  In the map-opening sweep 65 of 148 dialogue starts have a transcript. Every cue
  shown had one, and no transcribed line lacked a cue while a slot was free. The
  full scene/locale corpus and physical stereo-HUD qualification remain open.
  October 24: the stock subtitle runtime harness (16 checks) and a four-map speech
  sweep also pass on Linux x64.
  October 24, second round: the scripted-scene walk shows 1,050 distinct dialogue
  lines in both campaigns, 727 with a transcript; every cue shown had one, and no
  transcribed line lacked a cue while a slot was free. At the largest text in a
  portrait cinematic only one line fits below the artwork, so a lone caption now pages
  a line at a time there instead of covering the title text, and a speaker name no
  longer runs under the words: it is left out when wider than half the line (visual
  specification 1.26). Subtitle save/restore is now exercised by a real save and
  load, and captions resume where they were saved. The rest of the scene corpus,
  overlapping captions below a portrait picture at the largest text and physical
  stereo-HUD qualification remain open.
  [Caption evidence](../audio-voice-evidence.md#the-largest-captions).
  October 25: two overlapping captions at the largest portrait text now take one line
  each, the newer above the cinematic artwork and the older below it, both clear of the
  picture (visual specification 1.27). Subtitles pass a real save and load on Linux too,
  resuming where they were saved. With 90 s for each map's last conversations to finish,
  the scene walk starts 1,179 distinct dialogue lines (842 transcribed), every cue shown
  with a transcript and no dialogue heard while muted. Lines that wait on the player
  moving or fighting and physical stereo-HUD qualification remain open; the installed
  game has transcripts in English only, so other languages show English captions.
  [Two-speaker evidence](../audio-voice-evidence.md#two-speakers-at-the-largest-text).
  October 26: progression probes pair current-channel dialogue attribution with
  subtitle identifiers and transcript status, without recording proprietary text.
  Interrupted map chains are not accepted as full scene coverage. Complete
  gameplay-order coverage and physical stereo-HUD placement remain open.
  [Progression-audit evidence](../audio-voice-evidence.md#progression-audit-recovery-26-october-2026).
  November 6: with fights, the 42-map progression sweep starts 993 distinct
  dialogue lines (679 transcribed); every cue shown had a transcript. Two
  transcribed lines were heard without a cue, both at their very end: one voice
  already stopped, one 4.06 s into a 4.32 s line whose cue had ended with its
  logical playback. Across every retained
  report the corpus is now 1,546 distinct lines (954 stock, 592 Awakening). The
  installed game has English transcripts only, which the player guide states;
  ordered human play and physical stereo-HUD placement remain open.
  [Fight evidence](../audio-voice-evidence.md#fights-in-the-progression-audit-6-november-2026).
  November 13: implementation complete. The inventory confirms the installed
  assets have no more text to map: every stock lipSync transcript is in use, and
  Awakening's 45 unused ones belong to race samples no shader plays. The
  licensed authored mapping is therefore a caption-pack declaration, a lipSync
  named `subtitle/<sample path>` or, for a single-sample shader,
  `subtitle/<shader>`, checked before installed text and falling back to it.
  Packs carry their own localized text and leave lip sync alone; the repository
  ships none, and `audio_asset_inventory.py --pack-template` lists the 1,419
  stock and 72 Awakening gaps as empty entries. Missing coverage is explicit to
  players: `ui_subtitleUntranscribed` (default on, Settings > Audio in both UI
  modes, twelve languages) marks speech without a transcript in any slot the
  transcribed lines leave. A line that ends naturally holds its last words
  0.5 s, and a short line 1.5 s in all, closing the logical-clock tail the fight
  sweep found; stops and replacements still clear at once. Native selection
  tests and the stock, Awakening portrait Turkish and Classic runtime harnesses
  pass. Ordered human play and physical stereo-HUD placement remain the only
  open AUD-07 work.
  [Caption-pack evidence](../audio-voice-evidence.md#caption-packs-untranscribed-speech-and-held-captions-13-november-2026).
  November 17 (#221): the 13 November inventory missed two installed sources.
  Every stock voice shader without lip-sync text carries its script line as its
  description, and every one of the 692 helmet-radio `_h` copies replays a dry
  recording that has a transcript. Lines without lip-sync text of their own now
  take the dry transcript, then the cleaned script line (`source=script`),
  after caption packs and installed text. 1,329 of the 1,340 campaign gaps,
  including all 249 untranscribed radio lines, now show text; the eleven left
  are screams, laughter and pain, and the 64 multiplayer announcers stay
  uncaptioned.
  [Script-line evidence](../audio-voice-evidence.md#script-lines-and-helmet-radio-captions-17-november-2026).
