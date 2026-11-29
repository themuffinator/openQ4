# Voice generation breakdown (ElevenLabs)

Every voice line openQ4 needs that no installed recording can supply, for
single player (The Awakening, the stock campaign) and multiplayer, with the
voices, the consent questions, the cost and the work around it. Audited on 16
November 2026 from the source, the installed Awakening content (`q4xbase`), the
retail Quake 4 assets and the Steam paks. The machine-readable list is
[`voice-generation-lines.json`](voice-generation-lines.json), one entry per line
with its group, ID, voice, text, tier and notes. Schema 2 adds `voices`, the
profiles `tools/assets/elevenlabs_voice.py` designs and speaks with, and
optional per-line fields (`caption`, `preset`, `hive`, `reference_seconds`,
`original`, `target`, and `kind`/`duration_seconds`/`loop` for sound
effects).

## Summary

| Group | Clips | Characters | Tier | Voice |
| --- | --- | --- | --- | --- |
| Awakening m01 battle radio | 29 | 1,466 | required | 11 anonymous marines (stock or designed voices), Markswell (3) |
| Multiplayer announcer: missing events | 51 | 704 | required | the announcer |
| Multiplayer announcer: optional calls | 10 | 145 | optional | the announcer |
| Multiplayer announcer: mode and modifier names | 21 | 215 | optional | the announcer |
| Multiplayer announcer: end-game award names | 10 | 90 | optional | the announcer |
| Multiplayer quick chat | 16 | 156 | optional | a Marine and a Strogg player voice |
| Multiplayer announcer: the stock set re-voiced | 70 | 988 | only with a new announcer voice | the announcer |
| Awakening Valkaryne re-voiced | 37 (+6 sound effects) | 723 | required (2 optional), decided 28 November | the Valkaryne (designed, machine) |
| Awakening Darnell re-voiced | 165 | 7,161 | required, decided 28 November | Darnell (designed) |
| Awakening Strauss re-voiced | 25 | 2,918 | required, decided 29 November | Strauss (designed) |
| **Required** | **305** | **12,941** | | |
| **Everything** | **434 (+6 sound effects)** | **14,566** | | |

Not counted: the 100 m01 draft lines whose scenes the shipped maps do not have
(their scenes must exist first; see the
[register](awakening-missing-voice-lines.md#not-placed-no-scene-in-the-shipped-mission-100)),
and optional Arena Campaign introductions ("Introducing..." and 16 fighter
names).

The stock Quake 4 campaign has nothing to commission: every reachable retail
line that is missing is also missing its text, so retail is silent there too.

## The Valkaryne re-voiced

**Decision (the user, 28 November 2026).** The Valkaryne gets a new voice
for every line she has. She is visibly mechanical and soulless, so the voice is
heavily synthesised and menacing, and must not seem human. The alpha's takes are a
natural alto with a light metallic comb on the long ones. Next to a machine voice
they would sound like another character, so none of them is kept. They are a real
actor's performance: nothing is cloned, remixed or derived from them for shipping.

### Her sounds

The inventory reads the installed Awakening content: sound declarations,
including the entries `valkaryne.sndshd` declares without the `sound` keyword;
her definition's `snd_*` keys and the frame commands that play them; her
effects; and every speaker, radio call and script that plays a line.

**Voice: 37 lines, all recorded, all re-voiced.** Every one is listed under
[the lines](#awakening-valkaryne-re-voiced-37-clips-6-sound-effects-723-characters)
with its synthesis text, preset and where it plays. In summary:

| Where | Lines | How they play | Preset |
| --- | --- | --- | --- |
| m08 Cryofac, the core monitor | `vo_valk_iseeyou` | Radio on the monitor (`$valkaryne_voice`) in `CoreMonitor` | monitor |
| m08 Cryofac, Tak's death | `vo_valk_reborn`, `_stroggetern`, `_makrons`, `_immort`, `_racedies` | Radio on the monitor in `FinalValkaryne` | monitor |
| m08, placed nowhere | `vo_valk_timedie`, `vo_valk_youcntstop` | None: the monitor scene holds the screen 9 s, and the two need 13.9 s ([Cryofac, not placed](awakening-missions.md#not-placed)) | monitor (optional) |
| m09, through the level | `vo_valk_useless` to `vo_valk_youhum2` (`valk_speaker_1`-`_14`) | Global speakers fired by the level's triggers and scripts | nexus |
| m09, the boss fight | `vo_valk_youwillserv2` to `vo_valk_youpowstrgg` (`valk_speaker_15`-`_26`) | Revision 5's `openq4_valkTaunts` | nexus |
| m09, the boss's own | `vo_valk_advanevo` (intro), `_etern2` (undock), `_impstrgg2` (death) | `valkIntro`, `valkaryne_undock`, `valkDead` | nexus |

Lines spoken for the hive ("our", "we", "the Strogg", "All is Strogg") carry
`hive`, and the processing adds the collective to them. Two pairs share their
words, so each line is generated separately: `vo_valk_iseeyou` and
`vo_valk_timedie` for the monitors, and `_iseeyou2` and `_timedie2` for the
finale.

**Creature vocalisations: six candidates (optional).** These are sound effects,
not speech. Listen to each original before replacing it; nothing here has been
heard.

| Original | Plays as | Plays when |
| --- | --- | --- |
| `valkaryne_idle_breath.ogg` | `snd_idle`, `snd_plugin`, `snd_crouch` | Idle, docked, crouching |
| `valkaryne_pain_one` to `_four.ogg` | `snd_pain` | `pain1`-`pain6`, the docked flinches |
| `valkaryne_death.ogg` | `snd_death` | `death` |

**Body and weapons: kept.** These are machine sounds already, and nothing in
the request asks for them. They are footsteps (`snd_step`), walking, running
and turning servos, docking (`plugin`, `plugintoidle`, `runtoplugin`), evades,
the leans, melee and leap attacks, and weapon charges and shots
(`valkaryne_plugin_range`, `_plugin_range_big`, `_range_one`/`_two`, whose
files also serve `snd_range_fire_one`/`_two`). Also kept are the shockwave and
projectile spread, which belong to the cut attack. Her melee, leap and lean
sounds may be vocal efforts; listen before deciding. Her effects borrow the
Tank's railgun sounds (`tank_railgun`, `tank_chargerailgun`) and impact and
explosion sounds from the Gladiator and the player's weapons. Thirteen more
`valkaryne_*` declarations (machine gun, nail gun, missiles, growl, breathe,
swing) name files that were never made, and nothing plays them.

### The voice

The profile is `voices.valkaryne` in the line list:

- **Description** (499 characters, Voice Design's limit is 500): "A soulless
  machine intelligence speaking through a cybernetic war body; nothing human
  remains. Heavily synthesized, robotic voice: vocoded, metallic and resonant,
  flat controlled pitch, no breath, warmth or emotion. Low layered tones with a
  cold digital edge and faint electronic distortion. Slow, deliberate delivery;
  every word clipped and final. Unnerving, menacing calm, like a hive mind
  passing judgment. Feminine only in contour, never in warmth. Clean recording,
  no music or background noise."
- **Preview text:** original lines in her register, about 270 characters.
- **Models:** `eleven_ttv_v3` to design, `eleven_v3` to speak,
  `eleven_text_to_sound_v2` for the effects. Speech uses stability 0.7,
  similarity 0.8, style 0 and speed 0.85, for a slow and even delivery.
  `vo_valk_laff2` uses v3's `[menacing laughter]` tag; if a take comes out
  wrong, generate the laugh as a sound effect instead.

The character brief behind the description is her role in the content: the
Makron Guardian and data conduit, a pale human face sealed into a crowned war
machine. Her recordings were analysed for this brief on 28 November. The same
brief for every other speaking character, with the alpha's measured
registers, is [The Awakening's characters](awakening-characters.md).

### Generating

`tools/assets/elevenlabs_voice.py` runs the whole pipeline. It reads the key
from `ELEVENLABS_API_KEY` or, failing that, from a file holding only the key:
`~/.elevenlabs/api_key`, outside the repository (`ELEVENLABS_API_KEY_FILE` names
another path). You set the key yourself, and the tool never prints it. It writes
only under `.tmp/voice/valkaryne/`. Voice ids are kept there too, because they
belong to the account. A voice already designed in the ElevenLabs app skips
steps 1 and 2: record its id as `{"voice_id": "..."}` in `voice.json`, as was
done for the Valkaryne's voice on 28 November.

1. `design`: about three previews from the description (`design/*.mp3`,
   recorded with their `generated_voice_id`). Listen, and repeat with
   `--seed N` until one is right.
2. `create --preview <generated_voice_id>` saves it as a voice in the account.
3. `speak --takes 3 [--sfx]` writes three takes of each line (`dry/<id>.takeN.wav`).
   It requests 24 kHz PCM, which every plan has, and resamples to the game's
   44.1 kHz; `--format pcm_44100` needs Pro. Sound effects are requested as WAV,
   because their PCM is stereo. `--dry-run` prints the text and the character
   count without a request.
4. `process --all-takes` processes every take into `processed/takes/`, so takes
   are compared as they will sound. Write the choices in `picks.json`
   (`{"vo_valk_useless": 2, ...}`), then run `process` (`processed/<id>.wav`).

**Cost.** 723 characters × 3 takes is 2,169 characters for the speech. Add the
Voice Design previews, and, with `--sfx`, six sound effects × 3, billed by the
account's sound-effect pricing. Check the plan's credits first (see
[Cost](#cost)).

**Processing** (the `process` command). Each step is tied to her design or to
her original recordings:

| Step | Setting | Why |
| --- | --- | --- |
| Lowered core | −5 semitones | Her finale takes sit 4-7 semitones under her spoken ones. |
| Vocoder, about 70% of the mix | 28 bands from 80 Hz to 9 kHz; carrier a sawtooth root, fifth and octave following her pitch lowered 5 semitones with 35% of its movement, plus noise above 3 kHz | Synthesised and flat: "feminine only in contour". |
| Sub-octave | −12 semitones, at 0.4 | Weight and menace. |
| Ring modulation | 45 Hz, 30% depth, on the core | An electrical buzz under every word. |
| Metal | Comb at 0.84 ms, feedback 0.65 | The one machine trait her alpha takes had (measured), made stronger. |
| Grit | 2-8 kHz band crushed to 6 bits, held 4 samples, at 0.12 | Nexus data. |
| Hive (hive lines) | Three copies at +15, −20 and +25 cents, delayed 12, 19 and 27 ms | The Strogg speak through her. |
| Space | nexus: dark 1.3 s tail, 28% wet. monitor: 300 Hz-3.5 kHz speaker and a 0.3 s room | Global voice; Cryofac's screens. |
| Level | About −13 dBFS while speaking, soft ceiling −0.5 dBFS | Her originals' levels. |

The `creature` preset keeps the metal, the ring modulation and the grit, with
no vocoder, for the sound effects.

**Checked so far (no key).** `list` and `speak --dry-run` read all 43 entries.
`process --input` on five of the alpha's takes (`behold`, `youwillserv2`,
`impstrgg2`, `laff2` and the monitor line `racedies`) writes 44.1 kHz mono WAVs
to `.tmp/voice/valkaryne/audition/`, for a local listen only:

- the comb rises from 8 to 21-22 dB at 0.84 ms;
- the voice centres 4-7 semitones lower, and the sub-octave rises from −25 to
  −31 dB up to −10 to −17 dB;
- the laugh's pitch movement flattens to 1.5 semitones;
- speech lands at −13.1 to −13.4 dBFS (the monitor line at −14.7, after its
  band), with peaks −1.1 to −2.2 dBFS.

**Generated, 28 November 2026.** The user designed the voice in the
ElevenLabs app. A three-line pilot was approved, and then `speak --takes 3
--sfx` produced 111 speech takes (`eleven_v3`, 2,169 characters) and 18
sound-effect takes. None was silent, and every speech take runs 0.64-4.40 s.

- **Her voice is synthetic before any processing:** the raw takes sit at
  117-165 Hz and already carry a 14-18 dB comb at about 0.86 ms.
- **Effect PCM is stereo.** The effects first came back twice their length,
  because their headerless PCM is stereo and was read as mono. The received
  streams were de-interleaved and averaged, which restored 1, 3 and 4 s, and
  the tool now asks for WAV.
- **Processed takes** measure −14.7 to −12.5 dBFS while speaking, with peaks
  −2.2 to −0.9 dBFS. Every finale line fits the 7-second taunt slot.
- **Cryofac's monitor lines** come within 0.7 s of the originals.
  `vo_valk_timedie` and `vo_valk_youcntstop` now total 3.5 s against 13.9 s,
  which would fit the 9-second monitor scene that could not hold them.
- **The idle breath** loops in the game, so it must go in without the reverb
  tail and trim the processing adds.

The takes stay under `.tmp/voice/valkaryne/`; `install` encodes the chosen
ones into the game (below). Only the pilot has been listened to, by the user.

### In the game (28 November 2026)

`install` encodes the processed takes into `pak3`, the Awakening's pack (it
was `pak0` until 28 November), and writes their declarations; the game swaps
them in.

- **Audio.** 37 lines go under `sound/vo_openq4/valkaryne/`. A `sound/vo_<name>/`
  folder is the engine's dialogue path, so the lines get captions and follow
  Dialogue Volume, and the `sound/vo/` language remap leaves the folder alone.
  The four pains and the death go under `sound/openq4/valkaryne/`. Since
  28 November they are Ogg Vorbis at quality 0.6, as retail's voice is
  Vorbis: together about 1.4 MB (as WAV they were 10.4 MB). They ship in
  `pak3`, the Awakening's client-only pack, which a dedicated server can do
  without.
- **Declarations.** `sound/openq4_valkaryne.sndshd` declares `oq4_<name>` for
  each of her 37 line shaders, `valkaryne_pain` (four takes) and
  `valkaryne_death`, keeping the original's distances and volume.
  `lipsync/openq4_valkaryne.lipsync` gives each line an authored caption,
  `subtitle/oq4_<shader>`, with the original line's text, the laugh included.
- **The swap** (`ContentRepairs.inl`, "The Valkaryne's voice") runs while
  `g_awakeningValkaryneVoice` is 1, the saved default. It changes a name only
  when its `oq4_` declaration exists, and it does not depend on
  `g_awakeningContentRepairs`. Her sounds reach the game three ways, and each
  asks the swap:
  - a speaker's `s_shader`, at spawn and media precache;
  - her definition's `snd_*` keys, set on her map entities, which the
    definition's defaults never override;
  - a radio call (`Awakening_RecordedLine`), as it plays.
- **Not swapped.** Her idle breath stays the alpha's. Her docked idle is a
  2-frame animation that restarts `snd_plugin` every 350 ms (measured), so a
  4-second breath would be cut to its first third of a second. A breath worth
  replacing needs its own looping channel. Her body and weapon sounds stay too
  (see above).

Validation, on a hidden Windows x64 runtime built from this tree (the client
with the new `pak0`'s digest), sound device at zero volume, `s_showStartSound`
and `s_logSpeech`:

| Probe | Result |
| --- | --- |
| `m09swap_1` / `m09swap_cap` | The intro, a taunt, the laugh, undock and death lines play `oq4_vo_valk_*` from `sound/vo_openq4/`, classed as dialogue with authored captions; her pains and death play `oq4_valkaryne_pain`/`_death`. |
| `m09swap_0` | `g_awakeningValkaryneVoice 0`: the same moments play the alpha's `vo_valk_*`, `valkaryne_pain` and `valkaryne_death`. |
| `m08radio` | Cryofac's `FinalValkaryne` plays `oq4_vo_valk_reborn`, `_stroggetern`, `_makrons`, `_immort` and `_racedies` over the radio, as dialogue with captions. |
| `m09vsave` / `m09vload` | A save restored in a fresh process: a speaker still plays its new line, with its caption. |

`tools/tests/voice_generation_lines.py` checks the installed takes (44.1 kHz
mono Ogg Vorbis, read from their headers), that each `oq4_` declaration names exactly its installed takes,
a caption for every line, and that the swap runs before the content-repair
gate. Three negative controls were each rejected.

**Limits.**

- Only the three pilot lines have been heard, by the user; the full set has
  been measured, not listened to.
- The takes are each line's take 0 until `picks.json` changes them; then run
  `process` and `install`, and rebuild `pak3`.
- A save keeps the speakers and her keys as they were when its level started.
- **Usage rights.** The audio was generated on a paid ElevenLabs plan (the
  user confirmed this, 28 November 2026), which grants commercial use. The
  free plan would have required attribution. Future generations need a paid
  plan too, and the README credits ElevenLabs either way.
- The setting is console-only, like the other Awakening options.
- Vulkan, Linux and macOS were not run.

## Darnell re-voiced

**Decision (the user, 28 November 2026).** Darnell gets a new voice for every
line he has, and keeps his overdone tough-guy persona: the loudest, cockiest
man in the squad, whose swagger is an act for his men. A designed voice beside
the alpha's actor would sound like a second man, so all 165 of his lines are
re-voiced: the 164 the alpha recorded and `vo_dar_tre_reloading`, which it
never did. The character brief is
[The Awakening's characters](awakening-characters.md#darnell).

### The voice

The profile is `voices.darnell` in the line list. The user designed the voice
in the ElevenLabs app from the description below; the account lists it as
`generated`, a designed voice, which `elevenlabs_voice.py voice` checks before
recording its id (it refuses a clone). The description keeps to words Voice
Design can read: no "Strogg" or "Squibs", which mean nothing to it.

- **Description** (480 characters): "Loud, cocky American soldier in his
  early thirties, a combat veteran who plays the tough guy harder than anyone
  in his unit. Chesty, gravelly baritone with a swagger and a grin you can
  hear; blue-collar and streetwise, drops his g's. Fast, punchy delivery that
  swings from wisecracks to bellowed battlefield orders, laughing in the face
  of danger. The bravado hides real warmth for his men, and his rare quiet
  lines land hard. Clean studio recording, no music or background noise."
- **Speech:** `eleven_v3`, stability 0.5, similarity 0.8, speed 1.05 (he is
  the squad's fastest talker).
- **Performance tags** on 56 lines: `[shouting]` on exclaimed barks of five
  words or fewer; effort, pain and death tags on his wordless lines; `[sad]`,
  `[grim]`, `[sarcastic]`, `[cocky]` and `[laughs]` on the few lines whose
  scene asks for them, from Mitchell's death to his last joke in the freezer.
  Captions keep the original text.

### Generating

`speak --takes 3` produced 495 takes (21,483 characters) on the paid plan.
Each line's take is the one nearest the alpha's in length, so scenes timed to
the original still fit (`.tmp/voice/darnell/picks.json`; a listening pass can
change it). Chosen takes run a median 1.10 times the original's length,
0.82-2.62: the longest are his wordless efforts and two-word barks.

**Lip sync.** Darnell speaks face to face, so each new line needs mouth shapes
for its own timing. `install` keeps the original line's visemes and stretches
each word's shapes over the time the new take spends on that word; a word
the original lacks gets shapes from its letters. Word times come from
`align`:

- eleven_v3's own character timings (the `with-timestamps` request) keep the
  words' order and relative lengths, but run late and loose: on the pilot they
  placed the first word 0.2-0.4 s after the voice began.
- ElevenLabs Forced Alignment would measure the take itself, but the account's
  key is not permitted to use it.
- So `align` falls back to aligning locally: the text-to-speech timings are
  stretched onto the take's measured speech, and the word boundary nearest
  each pause of 120 ms or more moves into it. On the pilot the words then fall
  on the voiced stretches.

**Processing.** `human` keeps his voice dry (a 70 Hz high-pass, levelled to
the game's dialogue). `helmet` is for the 12 radio lines whose alpha takes are
cut below 250 Hz, as the races' helmet radio and Cryofac's radio are: a
320 Hz high-pass, a 7 kHz low-pass and a little drive. The installed takes
run 0.63-9.42 s, at -13.6 to -11.9 dBFS while speaking, peaks -3.8 to
-0.8 dBFS.

### In the game (28 November 2026)

- **Audio.** 165 Ogg Vorbis takes under `sound/vo_openq4/darnell/` (the
  dialogue path), 5.4 MB. `install` encodes them at quality 0.6 (about
  112 kbps) with libsndfile, through the `soundfile` Python package
  (`python -m pip install --user soundfile`); as WAV they were 34.3 MB. They
  ship in `pak3`, the Awakening's pack, with the rest of openQ4's Awakening
  content (11.7 MB in all).
- **Declarations.** `sound/openq4_darnell.sndshd` declares `oq4_<name>` for
  each line with the original's distances and volume.
  `lipsync/openq4_darnell.lipsync` gives each `oq4_<name>` its caption and
  retimed visemes; one declaration serves the face and the caption.
- **The swap** (`ContentRepairs.inl`, "Re-voiced characters") follows
  `g_awakeningDarnellVoice`, saved and on by default, independent of
  `g_awakeningContentRepairs`. The declaration's file says whose line it is,
  so later characters join with one table row and their own setting. His
  lines reach the game three ways, and each asks:
  - a speaker's dialogue keys (`lipsync_*`) and `s_shader`, rewritten on the
    map entity at spawn and media precache, with keys only the definition
    holds copied onto the entity;
  - speech under an old name that a script set at run time
    (`Awakening_SpeechNames`);
  - a radio call, after the radio repairs have found its recorded name
    (Cryofac's `vo_darn_dir` becomes `vo_darn_die`, then `oq4_vo_darn_die`).

Validation, on a hidden Windows x64 runtime built from this tree
(`.tmp/runtime/awakening-voice`), no sound device (`ALSOFT_DRIVERS=null`),
`s_showStartSound`, `s_logSpeech` and `fas_debug`:

| Probe | Result |
| --- | --- |
| `m04on` | In the prison, `openq4_testSpeak darnell` plays `oq4_vo_darn_shittrig` and `oq4_vo_darn_aboveus` face to face, under their retimed visemes, as dialogue with their captions; the radio plays `oq4_vo_darn_foxmeet`. |
| `m04off` | `g_awakeningDarnellVoice 0`: the same calls play the alpha's `vo_darn_*`. |
| `m04save` / `m04load` | A save restored in a fresh process: his speech and radio still play the new takes. |
| `m08radio` | Cryofac's radio repair: `vo_darn_dir` plays `oq4_vo_darn_die`; his entrance line plays its new take. |
| `m07radio` | The first race's radio plays his helmet lines, including one its own script starts (`oq4_vo_darn_reactcrit`). |

The probes log no new warnings. Two race lines load unprecached, as the race's
original radio lines do. `tools/tests/voice_generation_lines.py` checks his
165 entries, each installed take, its declaration, and a caption with
well-formed visemes for each line, and that his setting is wired as hers is.

**Limits.**

- Nothing has been listened to: the takes, the picks and the lip sync are
  measured, not heard or seen.
- Five of his m01 replies when talked to still play the missing-sample tone,
  in either voice: m01's key slip
  ([register](awakening-missing-voice-lines.md#m01-use-replies-23-open-recorded-a-key-slip)).
- A save keeps the keys its level started with.
- The squad around him keeps the alpha's actors.
- Vulkan, Linux and macOS were not run.

## Strauss re-voiced

**Decision (the user, 29 November 2026).** Strauss gets a new voice for his
25 Awakening lines, made the way Darnell's was. His 54 combat barks (pain,
death, thanks, armour repair: `lipsync_strauss_1`, `vo_9_7_*`) are retail
Quake 4's recordings and stay so, by the user's choice: in a fight he speaks
with retail's actor beside the new voice. The character brief is
[The Awakening's characters](awakening-characters.md#strauss).

### The voice

The profile is `voices.strauss` in the line list. The first id supplied (28
November) is listed by ElevenLabs as a clone of retail's Strauss, and `voice`
refused it. The user then designed one in the app from the description below;
the account lists it as `generated`, and the user confirmed it came from Voice
Design alone, not from the clone.

- **Description** (460 characters): "A man in his early thirties, a brilliant
  and arrogant military technician who thinks he is the smartest person in any
  room. He speaks quickly and precisely, in formal, complete sentences with
  careful, slightly over-pronounced diction. His melody is lively and
  lecturing, a little theatrical. His tone is cool, clipped and condescending
  rather than loud. Dry and impatient, he never shouts and rarely shows
  warmth. Clean studio recording, close mic, no effects."
- **Speech:** `eleven_v3`, stability 1.0 (Robust), similarity 0.8, speed 1.05
  (the alpha's Strauss is the fastest conversational talker of the
  principals). Every line opens with `[strong German accent]`. At stability
  0.5 without it the voice kept its timbre but its accent drifted towards
  British English on his formal, lecturing lines; the user compared seven
  settings on two lines and chose this one.
- **Further performance tags** on 4 lines: `[shouting]` and `[frustrated]` on his two
  lines from inside the tube, `[indignant]` on his first words after the
  rescue, `[frustrated]` on how close they came to the trunk lines. Captions
  keep the original text.

### How his lines play

Every spoken line is face to face: m05's scripts (`aiSpeakWait` on
`$strauss`), m06's briefing (`$cin_mcc2_strauss`), and the talk keys on m05's
`strauss` and m06's `STRAUSS2`. None plays by radio, so none needs the radio
or helmet sound. The alpha's 23 takes are full-band and dry (`human`).

Two lines are heard through the wall of the transport tube he is sealed in
(`vo_strauss_muff` in the prison, `vo_strauss_muffled` in bio-processing,
both captioned "(Muffled dialog)"). The alpha's takes have no words; they
measure 250 Hz-2 kHz with most of their energy at 600-900 Hz, nothing below
250 Hz and nothing above 3 kHz. openQ4 gives them words he would shout from
inside (`text` in the list), and the `tube` preset reproduces that wall: a
250 Hz high-pass and a 1.5 kHz low-pass, a short hollow comb and a little
room, about 4 dB below his dry lines. No shipped script plays either line
(only the unloaded `*_vo.script` drafts name them), so they wait for a scene
that does.

### Generating

`speak --takes 3` produced 75 takes (8,754 characters) on the paid plan, after
an A/B of seven settings on two lines (about 1,000 characters more). Each
line's take is the one nearest the alpha's in length
(`.tmp/voice/strauss/picks.json`; a listening pass can change it). The new
voice is slower than the alpha's: chosen takes run a median 1.26 times the
original's length, 1.07-1.52. Every scene that plays them waits for the line
to end (`aiSpeakWait`, the talk keys), so nothing is cut short.

**Lip sync** is Darnell's method: `align` (locally, as the account cannot use
Forced Alignment), then `install` retimes the original's visemes over each
word of the new take. The tube lines' originals have no words, so their mouth
shapes come from the new text's letters.

**Processing.** `human` for the 23 face-to-face lines (a 70 Hz high-pass,
levelled to the game's dialogue), `tube` for the two above. The installed
takes run 1.12-10.10 s, at -16.0 to -12.1 dBFS while speaking, peaks -3.0 to
-1.4 dBFS.

### In the game (29 November 2026)

- **Audio.** 25 Ogg Vorbis takes under `sound/vo_openq4/strauss/`, 1.7 MB
  (12.4 MB as WAV), in `pak3`.
- **Declarations.** `sound/openq4_strauss.sndshd` and
  `lipsync/openq4_strauss.lipsync`, as Darnell's.
- **The swap** is the "Re-voiced characters" table's second row:
  `openq4_strauss.sndshd` follows `g_awakeningStraussVoice`, saved and on by
  default. His barks have no `oq4_` declaration, so they keep retail's
  recordings in either setting.

Validation, on the hidden Windows x64 runtime built from this tree
(`.tmp/runtime/awakening-voice`), no sound device (`ALSOFT_DRIVERS=null`),
`s_showStartSound`, `s_logSpeech` and `fas_debug`:

| Probe | Result |
| --- | --- |
| `s_m05on` | In bio-processing, `openq4_testSpeak strauss` plays `oq4_vo_strauss_gratitude` and `_nowisee` face to face as dialogue with their captions and retimed visemes; his talk key plays `oq4_vo_strauss_confmak`; the tube line plays `oq4_vo_strauss_muffled`; his thanks bark stays retail's `vo_9_7_130_1`. |
| `s_m05off` | `g_awakeningStraussVoice 0`: the same calls play the alpha's `vo_strauss_*`; the bark is unchanged. |
| `s_m04` | In the prison, his pod's tube line plays `oq4_vo_strauss_muff`. |
| `s_m06` | On the MCC, `STRAUSS2` (the class `cin_mcc2_strauss` shares; the briefing's own entity is not spawned at map start) plays `oq4_vo_strauss_workingondata` and its talk key `oq4_vo_strauss_itoldcmdint`. |

The probes log no new warnings (the same 259 in m05 with the setting on and
off). `tools/tests/voice_generation_lines.py` checks his 25 entries, each
installed take, its declaration and caption with well-formed visemes, and his
setting's wiring.

**Limits.**

- Two lines were listened to by the user (the accent comparison) and three
  installed takes were sent; the rest are measured, not heard, and the lip
  sync is not seen.
- The briefing scene itself (m06's `cin_mcc2_strauss`) and m05's scripted
  rescue were not played through; their lines resolve through the same swap.
- A save keeps the keys its level started with.
- Vulkan, Linux and macOS were not run.

## Decisions before generating

1. **The announcer's voice.** Every new multiplayer line has to sound like the
   announcer it plays beside. The stock announcer is a real actor's
   performance, and ElevenLabs requires the voice owner's consent to clone an
   identifiable person (the cloning flow asks you to confirm it, and accounts
   that clone without it are banned). Three ways forward:
   - **Consent.** Clone the stock announcer with the permission of the actor
     and the rights holder. Then only the 51 required lines (plus any optional
     ones) are needed. Unlikely to be quick.
   - **A new openQ4 announcer (recommended).** Design an original voice with
     ElevenLabs Voice Design and record the whole set with it: the 51 new
     lines and the 70 stock lines, so a match never mixes two announcers.
     Ship it as a selectable announcer, keeping the stock one available.
     That adds the 70 "re-voiced" clips and a small selection mechanism.
   - **New lines in a different voice.** Cheapest, and every round mode would
     change voice mid-match. Not recommended.
2. **Markswell's third radio line.** `vo_4_2_11` and `vo_4_2_13` have recorded
   takes of him with the same or nearly the same words. "Breach those bunkers,
   Sergeant." (`vo_4_2_12`) has none: voicing it in his voice is cloning a real
   actor, with the same consent rule. Without consent: use his two takes and
   leave `vo_4_2_12` out (or give it to an anonymous radio voice).
3. **The anonymous marines** have no established voice. Each of the eleven
   speakers gets one voice for all of its lines, from the voice library or
   Voice Design: no consent question. The radio sound is added afterwards in
   openQ4's own processing, to match the battle's recorded radio.
4. **Listen before commissioning.** 922 recordings in the expansion's content
   are reached by nothing, about 48 minutes. Among them,
   `sound/vo_english/m04_stranarus_trench/` holds 68 files numbered like the m01
   draft. Their lengths fit some of the draft's lines (`4_5_2` to `4_5_5`, the
   Tiger squad ambush and "What the hell is that? / Oh shit!") and not others,
   so they are a different revision. A local transcription pass (Whisper)
   would settle which draft lines already exist and recover the words of the
   orphan takes. It needs a download (the Python package and a model), so it
   waits for a go-ahead.

## Fixes that need no generation

These came out of the same audit. Each is a recording the content already has.

| Gap | Lines | Finding | Fix |
| --- | --- | --- | --- |
| Cryofac: Darnell's radio intro (m08) | 2 | `nava_herightsrg.wav` (1.1 s) and `darn_dntwrryct.wav` (1.75 s) are recorded; only their declarations and captions are missing | Play them by path from the repairs table; write the captions by ear |
| m01 "+use" replies | 23 | The script sets talk keys to other keys' names (`"lipsync_darn_theywait"`) instead of sound names (`vo_darn_theywait`), so every reply plays the 186 ms missing-sample tone | Resolve the extra level in the repairs, for the m01 maps |
| m01 Darnell and Tak trench lines | 2 | Recorded under misspelt file names (`dar_tre_reloadig.wav`, `tak_tre_needcover.wav`); nothing calls them | None needed; only if a scene is found for them |
| m02 later "+use" replies | 14 | All recorded (33.5 s); keyed only in unused definitions | A placement question, like the Cryofac replies |
| m07 race radio | 45 | Recorded under `m08_race/` with caption text; no sound declarations | A placement question: the race's chatter script is switched off |
| Multiplayer team tie | — | A tied team match tells the Strogg "You win" (`MultiplayerGame.cpp:20382` compares with `>`) | A code fix, and the "Match drawn" line |
| Multiplayer spectators at match and round end | — | Judged by a stale team: may hear a win or loss line | A code fix; the caster lines above |
| Voice-command chat | — | `clientVoiceChat` looks for `snd_voc_*` keys no content defines, so it always prints "Voice command not found" | The quick-chat set above is the natural content for it |

## Output and integration

- **Format.** Awakening voice is 44.1 kHz, 16-bit mono WAV
  (`sound/vo_english/<mission>/`); openQ4's own voices install as 44.1 kHz
  mono Ogg Vorbis, a sixth of the size. The multiplayer announcer is 22.05 kHz mono
  Ogg Vorbis (`sound/vo_english/mp/`). Match loudness to the clips each line
  plays beside.
- **Where it ships.** Generated audio is original openQ4 content, so it can go
  in a pack under `content/baseoq4/` (or a separate voice pack if it should be
  optional). Nothing derived from the retail recordings goes into Git.
- **Declarations.** One sound declaration per line under the ID above, and a
  lip-sync declaration carrying the caption, so captions and subtitles work.
  The m01 radio placement picks its lines up with no further code.
- **Multiplayer code.** Each new announcer line needs a new `announcerSound_t`
  value before `AS_NUM_SOUNDS` and a matching `announcerSoundDefs[]` entry
  (index-parallel, no compile-time check). The aliases at
  `MultiplayerGame.h:227-235` then point at the new values. The values must
  stay under 256 (`ReceiveAnnouncer` reads a byte); there are 57 today.
- **Localization.** The game's text is localized; its voice is English only.
  ElevenLabs can render the same lines in other languages later.
- **Pipeline.** A script reads `voice-generation-lines.json`, calls the
  ElevenLabs API with each line's voice, writes the takes to `.tmp/`, and,
  once a take is chosen, converts and writes the declarations. The API key is
  read from `ELEVENLABS_API_KEY`, set by you.

## Cost

ElevenLabs bills credits per character: about one per character on its main
models, half on the faster ones. Plans, from third-party summaries of the
pricing page (check the page itself before buying):

| Plan | Price | Credits a month | Notes |
| --- | --- | --- | --- |
| Free | $0 | 10,000 | No commercial rights; attribution required |
| Starter | about $6 | 30,000 | Commercial rights; instant voice cloning |
| Creator | about $22 | 121,000 | Professional voice cloning; higher quality output |

The required lines are about 2,200 characters and everything is about 3,800.
At around five takes a line, that is roughly 11,000 and 19,000 credits, before
Voice Design previews, which draw on the same credits. **Starter covers the
required lines and probably everything in one month; Creator leaves room for
retakes and voice design.** Either can be cancelled after the month.

## The lines

#### Awakening m01 battle radio (29 clips, 1466 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `vo_4_2_2_3` | marine9 | Objective is lost, Command, please advise! |  |
| `vo_4_2_2_4` | marine9 | Oh fuck!  They're already here! |  |
| `vo_4_2_2_5` | marine8 | I need an evac now.  Now, dammit, now! |  |
| `vo_4_2_2_6` | marine8 | We've lost contact with Raptor and Venom squads. |  |
| `vo_4_2_2_1` | marine10 | They're all over us!  Oh god - (Static) |  |
| `vo_4_2_2_2` | marine10 | It's no good, Command.  We're gonna have to take the alternate route. |  |
| `vo_4_1_10` | marine7 | We're taking heavy fire, we've lost two port thrusters, and. |  |
| `vo_4_2_2_13` | marine4 | This isn't an assault, Command.  It's a fucking massacre. |  |
| `vo_4_2_2_12` | marine5 | They won't stop coming!  We've killed hundreds, they keep coming! |  |
| `vo_4_5_1` | marine3 | Tiger squad! |  |
| `vo_4_5_2` | marine9 | They were waiting for us! | m04_stranarus_trench/4_5_2.wav may already be this line: listen first |
| `vo_4_5_3` | marine4 | Tiger squad, fall back.  Fall back! | m04_stranarus_trench/4_5_3.wav may already be this line: listen first |
| `vo_4_2_2_7` | marine7 | Raptor squad is down.  They ambushed us.  I'm the only one left, the entire squad was wiped out. |  |
| `vo_4_2_2_8` | marine7 | Command, where is our fucking support? |  |
| `vo_4_2_11` | Markswell | Get moving, Marine. | recorded take vo_marks_getmov has the same words |
| `vo_4_2_2_11` | marine5 | Watch the turrets!  Watch the-- |  |
| `vo_4_2_12` | Markswell | Breach those bunkers, Sergeant. | no recorded take: needs his voice |
| `vo_4_2_2_14` | marine4 | Bunker eight-nine-bravo is clear! |  |
| `vo_4_2_13` | Markswell | You have your orders, Sergeant.  Find a way behind those turrets. | recorded take vo_marks_youhaveords is close |
| `vo_4_5_4` | marine12 | What the hell is that? | m04_stranarus_trench/4_5_4.wav may already be this line: listen first |
| `vo_4_5_5` | marine12 | Oh shit! | m04_stranarus_trench/4_5_5.wav may already be this line: listen first |
| `vo_4_2_2_9` | marine6 | Eastern approach is stalled.  They've got us pinned in.  We're not gonna last long. |  |
| `vo_4_2_2_15` | marine3 | We've breached the Northern wall.  We're 'go' for infiltration. |  |
| `vo_4_2_2_16` | marine3 | Mongoose squad is in position, awaiting further orders, Command. |  |
| `vo_4_2_2_17` | marine2 | (Cough) Command (Cough) Sector two-four-nine is lost. |  |
| `vo_4_2_2_18` | marine2 | It's a clusterfuck, Command, two squads killed right in front of me.  We need an updated sitrep.  Now! |  |
| `vo_4_2_2_10` | marine6 | Objective secure. |  |
| `vo_4_2_2_19` | marine1 | They're all dead!  All of'em.  I'm not letting'em take me, Command.  You hear me?  They won't take me! (Gunshot) |  |
| `vo_4_2_2_20` | marine1 | Oh shit!  They're taking us apart.  Twelfth mobile division was just fucking incinerated. You copy, Command? |  |

#### Multiplayer announcer: missing events (51 clips, 704 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `round_1..round_20` | announcer | Round one ... Round twenty | 20 clips; Clan Arena/Freeze Tag first-to-8 can reach round 15, si_roundLimit allows 99 |
| `round_final` | announcer | Final round | fallback past round twenty, and the deciding round |
| `match_point` | announcer | Match point |  |
| `round_won` | announcer | Round won | replaces the 'You score' alias (RoundGameState.cpp:927) |
| `round_lost` | announcer | Round lost | replaces the 'Enemy scores' alias (:929) |
| `round_draw` | announcer | Round draw | replaces the 'Teams are tied' alias (:925) |
| `round_marines_win` | announcer | Marines win the round | spectators and casters |
| `round_strogg_win` | announcer | Strogg win the round | spectators and casters |
| `last_standing` | announcer | Last one standing | replaces the 'One frag left' alias (RoundGameState.cpp:784, RoundModes.cpp:817) |
| `one_enemy_left` | announcer | One enemy remaining | the other side's view of the same event |
| `overtime` | announcer | Overtime! | timed overtime is text only today (GameState.cpp:121) |
| `match_marines_win` | announcer | Marines win the match | managed match end is silent for teams (MultiplayerGame.cpp:11656) |
| `match_strogg_win` | announcer | Strogg win the match |  |
| `match_draw` | announcer | Match drawn | a tie plays 'You win' to Strogg today (MultiplayerGame.cpp:20382, a bug) |
| `match_aborted` | announcer | Match aborted |  |
| `forfeit` | announcer | Forfeit | text only today |
| `mercy_rule` | announcer | Mercy rule | text only today |
| `timeout` | announcer | Timeout | MP-12 timeouts are text only (MultiplayerGame.cpp:23882) |
| `match_paused` | announcer | Match paused |  |
| `match_resumed` | announcer | Match resumed | 'Time in' (MultiplayerGame.cpp:23897); the resume countdown reuses three/two/one |
| `player_disconnected` | announcer | Player disconnected | disconnect pause (MultiplayerGame.cpp:23886) |
| `flag_marines_have` | announcer | Marines have the flag | CTF caster set: spectators hear nothing today (GameState.cpp:1557-1640) |
| `flag_strogg_have` | announcer | Strogg have the flag | CTF caster set |
| `flag_marines_dropped` | announcer | Marine flag dropped | CTF caster set |
| `flag_strogg_dropped` | announcer | Strogg flag dropped | CTF caster set |
| `flag_marines_returned` | announcer | Marine flag returned | CTF caster set |
| `flag_strogg_returned` | announcer | Strogg flag returned | CTF caster set |
| `marines_score` | announcer | Marines score | CTF caster set |
| `strogg_score` | announcer | Strogg score | CTF caster set |
| `armor_regeneration` | announcer | Armor regeneration | Awakening armour regen powerup plays 'Regeneration' (Player.cpp:6247) |
| `quad_loose` | announcer | Quad Damage is loose | Quad Hog modifier, text only (MultiplayerGame.cpp:27903) |
| `quad_hog` | announcer | You are the Quad Hog | Quad Hog modifier (MultiplayerGame.cpp:27856) |

#### Multiplayer announcer: optional calls (10 clips, 145 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `thirty_seconds` | announcer | Thirty seconds | clock and round timer |
| `ten_seconds` | announcer | Ten seconds |  |
| `overtime_2` | announcer | Second overtime | periods are unlimited (MultiplayerGame.cpp:7335) |
| `overtime_3` | announcer | Third overtime |  |
| `one_capture_left` | announcer | One capture remaining | CTF limit warning |
| `vote_next_map` | announcer | Vote for the next map | MP-13 end-of-match map pick is silent |
| `you_are_frozen` | announcer | You've been frozen | Freeze Tag, text only (RoundModes.cpp:286) |
| `thawed` | announcer | Thawed | Freeze Tag |
| `teammate_frozen` | announcer | Teammate frozen | Freeze Tag |
| `adrenaline` | announcer | Adrenaline | silent pickup (Player.cpp:6234) |

#### Multiplayer announcer: mode and modifier names (21 clips, 215 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `name_deathmatch` | announcer | Deathmatch | no code announces a mode today; needs a match-start intro |
| `name_team_deathmatch` | announcer | Team Deathmatch | no code announces a mode today; needs a match-start intro |
| `name_tourney` | announcer | Tourney | no code announces a mode today; needs a match-start intro |
| `name_duel` | announcer | Duel | no code announces a mode today; needs a match-start intro |
| `name_capture_the_flag` | announcer | Capture the Flag | no code announces a mode today; needs a match-start intro |
| `name_one_flag_ctf` | announcer | One Flag CTF | no code announces a mode today; needs a match-start intro |
| `name_arena_ctf` | announcer | Arena CTF | no code announces a mode today; needs a match-start intro |
| `name_deadzone` | announcer | DeadZone | no code announces a mode today; needs a match-start intro |
| `name_clan_arena` | announcer | Clan Arena | no code announces a mode today; needs a match-start intro |
| `name_freeze_tag` | announcer | Freeze Tag | no code announces a mode today; needs a match-start intro |
| `name_red_rover` | announcer | Red Rover | no code announces a mode today; needs a match-start intro |
| `name_instagib` | announcer | Instagib | no code announces a mode today; needs a match-start intro |
| `name_quad_hog` | announcer | Quad Hog | no code announces a mode today; needs a match-start intro |
| `name_vampiric_damage` | announcer | Vampiric Damage | no code announces a mode today; needs a match-start intro |
| `name_weapons_frenzy` | announcer | Weapons Frenzy | no code announces a mode today; needs a match-start intro |
| `name_rocket_arena` | announcer | Rocket Arena | no code announces a mode today; needs a match-start intro |
| `name_rail_arena` | announcer | Rail Arena | no code announces a mode today; needs a match-start intro |
| `name_nadefest` | announcer | NadeFest | no code announces a mode today; needs a match-start intro |
| `name_classic` | announcer | Classic | no code announces a mode today; needs a match-start intro |
| `name_instagib_ctf` | announcer | Instagib CTF | no code announces a mode today; needs a match-start intro |
| `name_classic_ctf` | announcer | Classic CTF | no code announces a mode today; needs a match-start intro |

#### Multiplayer announcer: end-game award names (10 clips, 90 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `award_lemming` | announcer | Lemming | text only in retail too; for an intermission awards reel (MP-12/MP-17) |
| `award_rail_master` | announcer | Rail Master | text only in retail too; for an intermission awards reel (MP-12/MP-17) |
| `award_rocket_sauce` | announcer | Rocket Sauce | text only in retail too; for an intermission awards reel (MP-12/MP-17) |
| `award_brawler` | announcer | Brawler | text only in retail too; for an intermission awards reel (MP-12/MP-17) |
| `award_sniper` | announcer | Sniper | text only in retail too; for an intermission awards reel (MP-12/MP-17) |
| `award_critical_failure` | announcer | Critical Failure | text only in retail too; for an intermission awards reel (MP-12/MP-17) |
| `award_team_player` | announcer | Team Player | text only in retail too; for an intermission awards reel (MP-12/MP-17) |
| `award_accuracy` | announcer | Accuracy | text only in retail too; for an intermission awards reel (MP-12/MP-17) |
| `award_frags` | announcer | Frags | text only in retail too; for an intermission awards reel (MP-12/MP-17) |
| `award_perfect` | announcer | Perfect | text only in retail too; for an intermission awards reel (MP-12/MP-17) |

#### Multiplayer quick chat (16 clips, 156 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `chat_marine_attack` | Marine player | Attack! | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_marine_defend` | Marine player | Defend! | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_marine_need_backup` | Marine player | Need backup! | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_marine_enemy_incoming` | Marine player | Enemy incoming! | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_marine_on_my_way` | Marine player | On my way. | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_marine_thanks` | Marine player | Thanks! | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_marine_nice_shot` | Marine player | Nice shot! | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_marine_good_game` | Marine player | Good game. | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_strogg_attack` | Strogg player | Attack! | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_strogg_defend` | Strogg player | Defend! | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_strogg_need_backup` | Strogg player | Need backup! | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_strogg_enemy_incoming` | Strogg player | Enemy incoming! | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_strogg_on_my_way` | Strogg player | On my way. | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_strogg_thanks` | Strogg player | Thanks! | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_strogg_nice_shot` | Strogg player | Nice shot! | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |
| `chat_strogg_good_game` | Strogg player | Good game. | the quick-chat wheel is text only (QuickChat.inl:140-152); clientVoiceChat has no snd_voc_* lines |

#### Multiplayer announcer: stock set re-voiced (only for a new announcer voice) (70 clips, 988 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `stock_three` | announcer | Three | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_two` | announcer | Two | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_one` | announcer | One | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_you_win` | announcer | You win | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_you_lose` | announcer | You lose | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_fight` | announcer | Fight! | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_sudden_death` | announcer | Sudden death | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_vote_failed` | announcer | Vote failed | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_vote_now` | announcer | Vote now | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_vote_passed` | announcer | Vote passed | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_one_frag` | announcer | One frag left | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_two_frags` | announcer | Two frags left | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_three_frags` | announcer | Three frags left | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_one_minute` | announcer | One minute remaining | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_five_minute` | announcer | Five minutes remaining | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_prepare_to_fight` | announcer | Prepare to fight | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_quad_damage` | announcer | Quad Damage | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_regeneration` | announcer | Regeneration | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_haste` | announcer | Haste | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_invisibility` | announcer | Invisibility | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tied_lead` | announcer | You are tied for the lead | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_taken_lead` | announcer | You have taken the lead | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_lost_lead` | announcer | You have lost the lead | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_enemy_score` | announcer | The enemy scores | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_you_score` | announcer | You score | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_teams_tied` | announcer | Teams are tied | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_strogg_lead` | announcer | Strogg lead | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_marines_lead` | announcer | Marines lead | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_join_marine` | announcer | You are on the Marines | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_join_strogg` | announcer | You are on the Strogg | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_ctf_you_have_flag` | announcer | You have the flag | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_ctf_team_has_flag` | announcer | Your team has the flag | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_ctf_enemy_has_flag` | announcer | The enemy has your flag | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_ctf_team_drops` | announcer | Your team dropped the flag | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_ctf_enemy_drops` | announcer | The enemy dropped your flag | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_ctf_flag_returned` | announcer | Your flag was returned | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_ctf_enemy_returns` | announcer | The enemy flag was returned | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_award_capture` | announcer | Capture | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_award_humiliation` | announcer | Humiliation | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_award_impressive` | announcer | Impressive | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_award_excellent` | announcer | Excellent | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_award_assist` | announcer | Assist | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_award_defense` | announcer | Defense | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_award_combo_kill` | announcer | Combo kill | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_award_rampage` | announcer | Rampage | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_award_holy_shit` | announcer | Holy shit! | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_advance` | announcer | You advance | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_start` | announcer | The tournament begins | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_done` | announcer | The tournament is over | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_eliminated` | announcer | You have been eliminated | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_won` | announcer | You won the tournament | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_prelims` | announcer | Preliminaries | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_quarter_finals` | announcer | Quarter finals | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_semi_finals` | announcer | Semi finals | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_final_match` | announcer | Final match | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_waiting` | announcer | Waiting for an arena | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_team_ammo_regen` | announcer | Team ammo regeneration | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_team_doubler` | announcer | Team doubler | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_guard` | announcer | Guard | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_scout` | announcer | Scout | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_doubler` | announcer | Doubler | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_ammo_regen` | announcer | Ammo regeneration | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_arena_1` | announcer | Join arena one | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_arena_2` | announcer | Join arena two | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_arena_3` | announcer | Join arena three | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_arena_4` | announcer | Join arena four | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_arena_5` | announcer | Join arena five | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_arena_6` | announcer | Join arena six | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_arena_7` | announcer | Join arena seven | exact retail words unconfirmed: no transcripts ship; listen before recording |
| `stock_tourney_arena_8` | announcer | Join arena eight | exact retail words unconfirmed: no transcripts ship; listen before recording |

#### Awakening Valkaryne re-voiced (37 clips, 6 sound effects, 723 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `vo_valk_useless` | valkaryne | Useless. | nexus; required; original 0.93 s; m09: speaker valk_speaker_1 <- moveIceCubeDown |
| `vo_valk_nohope` | valkaryne | There is no hope for you. | nexus; required; original 1.82 s; m09: speaker valk_speaker_2 <- trigger_once_10 |
| `vo_valk_racewill` | valkaryne | Your race will become ours. | nexus, hive; required; original 1.86 s; m09: speaker valk_speaker_3 <- trigger_once_11 |
| `vo_valk_defeat` | valkaryne | Defeat is inevitable. | nexus; required; original 1.4 s; m09: speaker valk_speaker_4 <- trigger_once_68 |
| `vo_valk_yield` | valkaryne | You will yield... or you will die. | nexus; required; original 2.45 s; m09: speaker valk_speaker_5 <- trigger_relay_24 |
| `vo_valk_behold` | valkaryne | Behold our perfection. | nexus, hive; required; original 1.74 s; m09: speaker valk_speaker_6 <- trigger_relay_25 |
| `vo_valk_allis` | valkaryne | All is Strogg. | nexus, hive; required; original 1.77 s; m09: speaker valk_speaker_7 <- trigger_once_70 |
| `vo_valk_deathserv` | valkaryne | In death, you will serve. | nexus; required; original 1.79 s; m09: speaker valk_speaker_8 <- trigger_once_71 |
| `vo_valk_makronrs` | valkaryne | The Makron will rise. | nexus; required; original 1.93 s; m09: speaker valk_speaker_9 <- trigger_once_15 |
| `vo_valk_iseeyou2` | valkaryne | I see you. | nexus; required; original 4.92 s; m09: speaker valk_speaker_10 <- trigger_once_16 |
| `vo_valk_timedie2` | valkaryne | Time to die. | nexus; required; original 4.76 s; m09: speaker valk_speaker_11 <- trigger_once_72 |
| `vo_valk_toolate2` | valkaryne | Too late. | nexus; required; original 3.67 s; m09: speaker valk_speaker_12 <- trigger_once_73 |
| `vo_valk_iamthestrg2` | valkaryne | I am... the Strogg. | nexus, hive; required; original 5.41 s; m09: speaker valk_speaker_13 <- trigger_once_30 |
| `vo_valk_youhum2` | valkaryne | You are human. | nexus; required; original 4.71 s; m09: speaker valk_speaker_14 <- trigger_once_19 |
| `vo_valk_youwillserv2` | valkaryne | You will serve me. | nexus; required; original 5.13 s; m09: speaker valk_speaker_15 <- openq4_valkTaunts (M09 revision 5) |
| `vo_valk_laff2` | valkaryne | [menacing laughter] Ha... ha... ha... ha. | nexus; required; original 5.32 s; m09: speaker valk_speaker_16 <- openq4_valkTaunts (M09 revision 5) |
| `vo_valk_witnesso2` | valkaryne | Witness... your oblivion. | nexus; required; original 5.78 s; m09: speaker valk_speaker_17 <- openq4_valkTaunts (M09 revision 5) |
| `vo_valk_behold2` | valkaryne | Behold... Strogg glory. | nexus, hive; required; original 5.55 s; m09: speaker valk_speaker_18 <- openq4_valkTaunts (M09 revision 5) |
| `vo_valk_persist2` | valkaryne | Your persistence... is your weakness. | nexus; required; original 6.41 s; m09: speaker valk_speaker_19 <- openq4_valkTaunts (M09 revision 5) |
| `vo_valk_suffer2` | valkaryne | Suffer. | nexus; required; original 3.55 s; m09: speaker valk_speaker_20 <- openq4_valkTaunts (M09 revision 5) |
| `vo_valk_pain2` | valkaryne | Pain. | nexus; required; original 2.9 s; m09: speaker valk_speaker_21 <- openq4_valkTaunts (M09 revision 5) |
| `vo_valk_conq2` | valkaryne | Conquest. | nexus; required; original 3.48 s; m09: speaker valk_speaker_22 <- openq4_valkTaunts (M09 revision 5) |
| `vo_valk_human2` | valkaryne | Humanity... is mine. | nexus; required; original 5.22 s; m09: speaker valk_speaker_23 <- openq4_valkTaunts (M09 revision 5) |
| `vo_valk_power2` | valkaryne | My power... is beyond limits. | nexus; required; original 5.64 s; m09: speaker valk_speaker_24 <- openq4_valkTaunts (M09 revision 5) |
| `vo_valk_yousee2` | valkaryne | You see my power. | nexus; required; original 5.43 s; m09: speaker valk_speaker_25 <- openq4_valkTaunts (M09 revision 5) |
| `vo_valk_youpowstrgg` | valkaryne | You see the power... of the Strogg. | nexus, hive; required; original 6.22 s; m09: speaker valk_speaker_26 <- openq4_valkTaunts (M09 revision 5) |
| `vo_valk_advanevo` | valkaryne | Advancement... Evolution... Perfection. | nexus; required; original 8.03 s; m09: speaker valk_speaker_27 <- valkIntro |
| `vo_valk_etern2` | valkaryne | Eternal. | nexus; required; original 3.69 s; m09: speaker valk_speaker_28 <- valkaryne_undock |
| `vo_valk_impstrgg2` | valkaryne | Impossible... We are Strogg. | nexus, hive; required; original 6.92 s; m09: speaker valk_speaker_29 <- valkDead |
| `vo_valk_iseeyou` | valkaryne | I see you. | monitor; required; original 3.81 s; m08: monitor/radio $valkaryne_voice <- CoreMonitor |
| `vo_valk_timedie` | valkaryne | Time to die. | monitor; optional; original 4.88 s; m08: recorded, placed nowhere (the monitor scene holds the screen 9 s; with vo_valk_timedie this needs 13.9 s) |
| `vo_valk_youcntstop` | valkaryne | You cannot stop us. | monitor, hive; optional; original 5.2 s; m08: recorded, placed nowhere (the monitor scene holds the screen 9 s; with vo_valk_timedie this needs 13.9 s) |
| `vo_valk_reborn` | valkaryne | Reborn. | monitor; required; original 1.21 s; m08: monitor/radio $valkaryne_voice <- FinalValkaryne |
| `vo_valk_stroggetern` | valkaryne | The Strogg are eternal. | monitor, hive; required; original 1.6 s; m08: monitor/radio $valkaryne_voice <- FinalValkaryne |
| `vo_valk_makrons` | valkaryne | The Makrons... | monitor; required; original 1.1 s; m08: monitor/radio $valkaryne_voice <- FinalValkaryne |
| `vo_valk_immort` | valkaryne | ...are immortal. | monitor, hive; required; original 0.93 s; m08: monitor/radio $valkaryne_voice <- FinalValkaryne |
| `vo_valk_racedies` | valkaryne | Your race dies here. | monitor; required; original 1.53 s; m08: monitor/radio $valkaryne_voice <- FinalValkaryne |
| `valkaryne_idle_breath` | valkaryne (sound effect) | Slow mechanical breathing of a female cyborg war machine: hydraulic intake, hissing exhale, low servo hum, synthetic and cold, seamless loop. | sound effect, 4 s, loop; vocalisation for snd_idle, snd_plugin, snd_crouch; replaces sound/strogg/valkaryne/valkaryne_idle_breath.ogg; listen to the original first |
| `valkaryne_pain_one` | valkaryne (sound effect) | Short distorted shriek of a synthetic female cyborg in pain, metallic, electronic glitch, no human breath. | sound effect, 1 s; vocalisation for snd_pain (pain1-6, plugin_pain1/2); replaces sound/strogg/valkaryne/valkaryne_pain_one.ogg; listen to the original first |
| `valkaryne_pain_two` | valkaryne (sound effect) | Sharp mechanical female screech of pain, vocoded and metallic, abrupt. | sound effect, 1 s; vocalisation for snd_pain; replaces sound/strogg/valkaryne/valkaryne_pain_two.ogg; listen to the original first |
| `valkaryne_pain_three` | valkaryne (sound effect) | Guttural synthetic female growl of pain with digital distortion and servo whine. | sound effect, 1 s; vocalisation for snd_pain; replaces sound/strogg/valkaryne/valkaryne_pain_three.ogg; listen to the original first |
| `valkaryne_pain_four` | valkaryne (sound effect) | Electronic female cry of pain breaking into static, metallic resonance. | sound effect, 1 s; vocalisation for snd_pain; replaces sound/strogg/valkaryne/valkaryne_pain_four.ogg; listen to the original first |
| `valkaryne_death` | valkaryne (sound effect) | Dying female cyborg machine: a long vocoded scream collapsing into electronic static and a falling power-down whine. | sound effect, 3 s; vocalisation for snd_death; replaces sound/strogg/valkaryne/valkaryne_death.ogg; listen to the original first |

#### Awakening Darnell re-voiced (165 clips, 7161 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `vo_darn_stopworry` | darnell | Stop worryin doc, those Tetranode squads are some of the marine core's finest- the Squibs don't stand a chance. | human; m01_stranarus_trench; original 6.02 s |
| `vo_nava_shutupnav` | darnell | Shut up Navajas! You and Sci-Tech get your gear ready. The new Sarge isn't going to put up with your shit. | human; m01_stranarus_trench; original 5.91 s |
| `vo_darn_yeahknwdek` | darnell | Yea - I know him. Name's Dekard. We were in the same unit during the Earth invasion - man, that was some crazy shit. Strogg just kept comin'.. | human; m01_stranarus_trench; original 8.08 s |
| `vo_darn_holdonman` | darnell | [shouting] Hold on man, grab on! | human; m01_stranarus_trench; original 1.63 s |
| `vo_darn_shit` | darnell | [shouting] Shit! | human; m01_stranarus_trench; original 0.75 s |
| `vo_darn_dekoverhr` | darnell | [shouting] Dekard! Over here! | human; m01_stranarus_trench; original 1.61 s |
| `vo_darn_dekhere` | darnell | [shouting] Dekard! Here! | human; m01_stranarus_trench; original 1.24 s |
| `vo_darn_welandmss` | darnell | We landed in a real mess huh? The rest of the squad moved ahead to provide support for Hades and Atlas squads, they're getting torn to shreds by these Strogg turrets. | human; m01_stranarus_trench; original 7.9 s |
| `vo_darn_wenedgetmv` | darnell | We need to get moving, stay low and take cover when those Strogg turrets take aim. | human; m01_stranarus_trench; original 3.82 s |
| `vo_darn_letsgo` | darnell | [shouting] Let's go! | human; m01_stranarus_trench; original 0.78 s |
| `vo_darn_theywait` | darnell | They're waiting on us, Dekard. | human; m01_stranarus_trench, Darnell +use; original 1.31 s |
| `vo_darn_therest` | darnell | The rest of the Squad is pinned down ahead, we need to move! | human; m01_stranarus_trench, Darnell +use; original 2.92 s |
| `vo_darn_thisreminsthat` | darnell | This reminds of that shit-storm we made it through back on Earth, eh Dekard? | human; m01_stranarus_trench, Darnell +use; original 3.67 s |
| `vo_darn_holdon` | darnell | Hold on, we need to stay back until those fire positions are off of us. | human; m01_stranarus_trench; original 3.51 s |
| `vo_darn_marinegtdwn` | darnell | Marine! Get down! You're in their line of fire! | human; m01_stranarus_trench; original 2.66 s |
| `vo_darn_okgtrdymv` | darnell | Ok, get ready to move. | human; m01_stranarus_trench; original 1.76 s |
| `vo_darn_gogogo` | darnell | [shouting] Go Go Go! | human; m01_stranarus_trench; original 1.1 s |
| `vo_darn_gonow1` | darnell | [shouting] Go! Now! | human; m01_stranarus_trench; original 1.04 s |
| `vo_darn_okltsgo1` | darnell | [shouting] Ok, let's go! | human; m01_stranarus_trench; original 1.22 s |
| `vo_darn_strg1` | darnell | [shouting] Strogg! | human; m01_stranarus_trench; original 0.91 s |
| `vo_darn_openfr1` | darnell | [shouting] Open Fire! | human; m01_stranarus_trench; original 1.12 s |
| `vo_darn_dekexposcvr` | darnell | Dekard! You're exposed, get to cover! | human; m01_stranarus_trench; original 1.98 s |
| `vo_darn_keepmov` | darnell | Keep movin' | human; m01_stranarus_trench; original 0.83 s |
| `vo_darn_sqddedah` | darnell | The squad is dead ahead | human; m01_stranarus_trench; original 1.3 s |
| `vo_darn_tkcov` | darnell | [shouting] Take cover! | human; m01_stranarus_trench; original 0.83 s |
| `vo_darn_strggturrdwn` | darnell | The Strogg turrets are on us, get down! | human; m01_stranarus_trench; original 2.0 s |
| `vo_darn_webefine` | darnell | Well be fine, Dekard. The lieutenant and I can hold our own. | human; m01_stranarus_trench, Darnell +use; original 2.92 s |
| `vo_darn_getgoforev` | darnell | Get going Dekard, we can't stay here forever. | human; m01_stranarus_trench, Darnell +use; original 2.3 s |
| `vo_darn_yessir2` | darnell | Yes sir. | human; m01_stranarus_trench; original 0.95 s |
| `vo_dar_tre_stayback` | darnell | [shouting] Stay back! | human; m01_stranarus_trench; original 0.88 s |
| `vo_dar_tre_hold` | darnell | [shouting] Hold on! | human; m01_stranarus_trench; original 0.8 s |
| `vo_dar_tre_whatdoing` | darnell | Dekard, what are you doing? | human; m01_stranarus_trench; original 1.45 s |
| `vo_dar_tre_go` | darnell | [shouting] Go! | human; m01_stranarus_trench; original 0.75 s |
| `vo_dar_tre_move` | darnell | [shouting] Move! | human; m01_stranarus_trench; original 0.88 s |
| `vo_dar_tre_moving` | darnell | Moving | human; m01_stranarus_trench; original 0.86 s |
| `vo_dar_tre_moving2` | darnell | I'm moving | human; m01_stranarus_trench; original 0.86 s |
| `vo_dar_tre_reloading` | darnell | [shouting] They're reloading, go! | human; m01_stranarus_trench; the alpha never recorded it |
| `vo_dar_tre_takecover` | darnell | [shouting] Take cover! | human; m01_stranarus_trench; original 0.93 s |
| `vo_dar_tre_getcover` | darnell | [shouting] Get to cover! | human; m01_stranarus_trench; original 1.13 s |
| `vo_dar_tre_atlasflank` | darnell | [shouting] Atlas is moving to flank! | human; m01_stranarus_trench; original 1.63 s |
| `vo_dar_tre_moveup` | darnell | [shouting] Move up marines! | human; m01_stranarus_trench; original 1.28 s |
| `vo_dar_tre_stop` | darnell | [shouting] Everybody stop! | human; m01_stranarus_trench; original 1.11 s |
| `vo_dar_tre_getdown` | darnell | [shouting] Dekard! Get down! | human; m01_stranarus_trench; original 1.21 s |
| `vo_dar_tre_harvester` | darnell | [shouting] Harvester! | human; m01_stranarus_trench; original 1.03 s |
| `vo_dar_tre_getharvest` | darnell | [shouting] Get Down! Harvester! | human; m01_stranarus_trench; original 1.5 s |
| `vo_dar_tre_coverwalk` | darnell | Dekard, keep us covered while we move this walker! | human; m01_stranarus_trench; original 2.29 s |
| `vo_dar_tre_123move` | darnell | On three, one, two THREE. | human; m01_stranarus_trench; original 2.37 s |
| `vo_dar_tre_urgmove` | darnell | [straining hard] Urghhh! | human; m01_stranarus_trench; original 1.03 s |
| `vo_dar_tre_got_it_go` | darnell | [shouting] Got it! Let's go! | human; m01_stranarus_trench; original 0.94 s |
| `vo_dar_tre_letsmove` | darnell | [shouting] Got it, Let's move! | human; m01_stranarus_trench; original 1.16 s |
| `vo_dar_tre_comeon` | darnell | [shouting] Dekard, come on, let's go! | human; m01_stranarus_trench; original 1.38 s |
| `vo_dar_harvestleg` | darnell | We need to move this harvester leg! | human; m01_stranarus_trench; original 1.43 s |
| `vo_dar_tre_behindyou` | darnell | Dekard, behind you, keep us covered! | human; m01_stranarus_trench; original 1.87 s |
| `vo_dar_tre_again123move` | darnell | Again, on three, one, two, three! | human; m01_stranarus_trench; original 3.1 s |
| `vo_tak_tre_urgmove2` | darnell | [straining hard] Urgghh! | human; m01_stranarus_trench; original 0.58 s |
| `vo_dar_tre_letsgo` | darnell | [shouting] Let's go! | human; m01_stranarus_trench; original 0.79 s |
| `vo_dar_tre_stroggturrets` | darnell | This channel is directly in line with the Strogg turrets. | human; m01_stranarus_trench; original 2.3 s |
| `vo_dar_tre_shreds` | darnell | They'll tear us to shreds unless we move while they reload. | human; m01_stranarus_trench; original 2.67 s |
| `vo_dar_tre_movereload` | darnell | We need to move while they are reloading! | human; m01_stranarus_trench; original 1.66 s |
| `vo_darn_ltmitchwnd` | darnell | Lieutenant, Mitchell has stabilized the wounded, we are pushing into the facility | human; m02_trian; plays by radio; original 4.24 s |
| `vo_darn_yessir` | darnell | Yes sir. | human; m02_trian; plays by radio; original 0.86 s |
| `vo_darn_mitchlocterm` | darnell | Darnell here, Mitchell and I have located a terminal that Tak needs to ID for data mining, could be paydirt. | human; m02_trian; plays by radio; original 5.9 s |
| `vo_darn_copylttell` | darnell | Copy Lieutenant, tell that pair to double time it, we've got some company down here. | human; m02_trian; plays by radio; original 3.89 s |
| `vo_darn_gladjoin` | darnell | Glad you two could join us! | human; m02_trian; original 1.68 s |
| `vo_darn_calmmitch` | darnell | Calm down Mitch. | human; m02_trian; original 1.08 s |
| `vo_darn_strogg3` | darnell | [shouting] Strogg! | human; m02_trian; original 0.95 s |
| `vo_darn_greatmake` | darnell | Great, make sure and tell that to the Strogg. | human; m02_trian; original 2.5 s |
| `vo_darn_darndekrais` | darnell | Darnell and Dekard, raising hell once again! | human; m02_trian, Darnell +use; original 2.4 s |
| `vo_darn_squibsdont` | darnell | The Squibs don't stand a chance! | human; m02_trian, Darnell +use; original 1.9 s |
| `vo_darn_hmmonlyway` | darnell | Hmm, this is the only way - Mitchell, help me with the door. | human; m02_trian; original 3.8 s |
| `vo_darn_takgetunderths` | darnell | Tak, get under this door and see if there is an access panel on the other side. | human; m02_trian; original 3.45 s |
| `vo_darn_takgetdoor` | darnell | Tak, get through this door and see if there is an access panel on the other side | human; m02_trian; original 3.27 s |
| `vo_darn_pain` | darnell | [grunts in pain] Urrggh! | human; m02_trian; original 0.91 s |
| `vo_darn_dekseefind` | darnell | Dekard, see if you can find something to shove under this door. | human; m02_trian; original 2.95 s |
| `vo_darn_takfindany` | darnell | [shouting] Tak, you find anything?! | human; m02_trian; original 1.79 s |
| `vo_darn_dekforget` | darnell | Dekard, forget it, get under the door. | human; m02_trian; original 2.32 s |
| `vo_darn_dekgothru` | darnell | [shouting] Dekard, go through the door! | human; m02_trian; original 1.36 s |
| `vo_darn_dekhrry` | darnell | [shouting] Dekard, hurry up! | human; m02_trian; original 1.06 s |
| `vo_darn_comondek` | darnell | Come on Dekard, we can't hold this any longer! | human; m02_trian; original 2.86 s |
| `vo_darn_pain2` | darnell | [grunts in pain] Ugh! | human; m02_trian; original 1.17 s |
| `vo_darn_takmeetmarks` | darnell | Tak, Dekard, we're meeting back up with Markswell and Navajas, you should keep moving | human; m02_trian; plays by radio; original 4.06 s |
| `vo_darn_itnotthatbg` | darnell | It's not that big, the REAL big ones take more than just Dekard here to take down! | human; m02_trian; original 3.84 s |
| `vo_darn_alrightvans` | darnell | Allright! Vansen's back, this time with some heavier air support firepower! | human; m02_trian; original 4.1 s |
| `vo_darn_townsatk` | darnell | Townsend and Atkins weren't so lucky. | human; m03_airassault; original 1.96 s |
| `vo_darn_goodhobtakdek` | darnell | [shouting] Good job Tak and Dekard! | human; m03_airassault; original 1.44 s |
| `vo_darn_whathellwar` | darnell | What the hell, this war just took ten steps in the wrong direction. | human; m03_airassault; original 3.61 s |
| `vo_darnell_wetwomen` | darnell | [shouting] We're two men short! | human; m03_airassault; original 1.29 s |
| `vo_darn_topsideturr` | darnell | Topside turret good to go. | human; m03_airassault; plays by radio; original 1.84 s |
| `vo_darn_gotalock` | darnell | I got a lock. Strogg down. | human; m03_airassault; original 1.75 s |
| `vo_darn_watchtarg` | darnell | Watch out, Dekard, target headed your way. | human; m03_airassault; plays by radio; original 2.31 s |
| `vo_darn_flydown` | darnell | Flyer down. | human; m03_airassault; plays by radio; original 1.06 s |
| `vo_darn_destdown` | darnell | Destroyer down. | human; m03_airassault; original 1.25 s |
| `vo_darn_threemore` | darnell | Three more down. | human; m03_airassault; plays by radio; original 1.2 s |
| `vo_darn_cannonsuseless` | darnell | Cannons are useless, I'm switching to missiles. | human; m03_airassault; original 2.3 s |
| `vo_darn_illkeepcov` | darnell | I'll keep us covered, go Dekard. | human; m03_airassault; plays by radio; original 1.77 s |
| `vo_darn_rogerthtlt` | darnell | Roger that lieutenant. | human; m03_airassault; original 1.23 s |
| `vo_darn_shitgunsdead` | darnell | Shit, my guns are dead, missiles are dead too. | human; m03_airassault; plays by radio; original 2.71 s |
| `vo_darn_sittduck` | darnell | Come on Dekard, we're sitting ducks here! | human; m03_airassault; plays by radio; original 2.31 s |
| `vo_darn_firingweback` | darnell | [shouting] Firing! We're back up! | human; m03_airassault; plays by radio; original 1.75 s |
| `vo_darn_ishldbrt` | darnell | I should've brought my shotgun for this shit. | human; m04_prison, Darnell +use; original 2.02 s |
| `vo_darn_justlikeold` | darnell | Just like the good old days eh Deckard? | human; m04_prison, Darnell +use; original 1.64 s |
| `vo_darn_letsgetmov` | darnell | [shouting] Let's get movin! | human; m04_prison, Darnell +use; original 0.95 s |
| `vo_darn_shittrig` | darnell | Shit, they triggered the alarm. | human; m04_prison; original 1.79 s |
| `vo_darn_ifoundh` | darnell | I found the hatch. | human; m04_prison; original 1.07 s |
| `vo_darn_overhere3` | darnell | Over here. | human; m04_prison; original 0.88 s |
| `vo_darn_thistunn` | darnell | This tunnel is some kind of heat exchanger, your cold cannon should allow you to bypass the high temperature exhaust. | human; m04_prison; original 4.92 s |
| `vo_darn_imonit` | darnell | I'm on it. Cover me. | human; m04_prison; original 1.23 s |
| `vo_darn_iseeit` | darnell | I see it. | human; m04_prison; plays by radio; original 0.72 s |
| `vo_darn_gettclose` | darnell | Getting close. | human; m04_prison; plays by radio; original 0.76 s |
| `vo_darn_almostthr` | darnell | Almost there. | human; m04_prison; plays by radio; original 0.84 s |
| `vo_darn_gotitkeep` | darnell | Got it. Keep 'em off me 'til I get back. | human; m04_prison; plays by radio; original 1.97 s |
| `vo_darn_lookcondits` | darnell | Look at these conditions. | human; m04_prison; original 1.63 s |
| `vo_darn_anystrauss` | darnell | Are any of these Strauss? | human; m04_prison; original 1.36 s |
| `vo_darn_falcsqenroute` | darnell | This is Falcon squad, en route to your location. | human; m04_prison; original 2.35 s |
| `vo_darn_dekifyouman` | darnell | Dekard, If you man that mounted turret, I'll cover Tak up close. | human; m04_prison; original 3.02 s |
| `vo_darn_incom3` | darnell | [shouting] Incoming! | human; m04_prison; original 0.93 s |
| `vo_darn_aboveus` | darnell | [shouting] Above us! | human; m04_prison; original 0.85 s |
| `vo_darn_foxsquad` | darnell | Fox squad, we've got a live marine at our location in no condition to join us | human; m04_prison; original 3.51 s |
| `vo_darn_whatgoon` | darnell | What's going on? | human; m04_prison; original 0.95 s |
| `vo_darn_wednttime` | darnell | We don't have a lot of time, Tak. Find him. | human; m04_prison; original 1.97 s |
| `vo_darn_lookslikeweatt` | darnell | Looks like we've attracted some attention | human; m04_prison; original 1.68 s |
| `vo_darn_wherestrss` | darnell | Where's Strauss? | human; m04_prison; original 0.91 s |
| `vo_darn_whattalk` | darnell | What are you talking about? | human; m04_prison; original 0.97 s |
| `vo_darn_takfndstrs` | darnell | Tak, find Strauss. | human; m04_prison; original 1.58 s |
| `vo_darn_whathapp` | darnell | What happened? | human; m04_prison; original 0.67 s |
| `vo_darn_secdoors` | darnell | Secure these doors. | human; m04_prison; original 1.26 s |
| `vo_darn_weholed` | darnell | We're holed up in a control room that can track Strauss, but it sounds like we're about to have some serious company. | human; m04_prison; original 4.48 s |
| `vo_darn_openfire` | darnell | [shouting] Open fire! | human; m04_prison; original 1.03 s |
| `vo_darn_navamarkwhr` | darnell | Navajas, Markswell, where are you? | human; m04_prison; original 1.67 s |
| `vo_darn_howlongwe` | darnell | How long do we have? | human; m04_prison; original 0.91 s |
| `vo_darn_wegotincom` | darnell | We've got incoming! The Strogg are trying get back in here! | human; m04_prison; original 2.46 s |
| `vo_darn_foxmeet` | darnell | Dekard, Tak needs to stay at the control terminal if he's going to keep tracking Strauss. Navajas and I will hold this position with him. I've sent Mitchell and a member of Fox squad to meet up with you. | human; m04_prison; plays by radio; original 8.68 s |
| `vo_darn_dammitch` | darnell | [sad] Damn, Mitchell...This was his first tour. We can't just leave him here.. | human; m05_bio; original 4.23 s |
| `vo_darn_roomclr` | darnell | Room clear, Tak, Navajas, move up with Strauss. | human; m05_bio; original 2.58 s |
| `vo_darn_allclr` | darnell | All clear. | human; m05_bio; original 0.7 s |
| `vo_darn_takmoveup` | darnell | Tak, move up. | human; m05_bio; original 0.86 s |
| `vo_darn_taklift` | darnell | Tak, we need you at this lift. | human; m05_bio; original 1.29 s |
| `vo_darn_evlift` | darnell | Everybody on the lift, let's move | human; m05_bio; original 1.59 s |
| `vo_darn_ahwhthell` | darnell | Ah what the hell? | human; m05_bio; original 1.0 s |
| `vo_darn_getout` | darnell | We need to get hell outta here. | human; m05_bio, Darnell +use; original 1.11 s |
| `vo_darn_workloc` | darnell | Good work locating Strauss Dekard. | human; m05_bio, Darnell +use; original 1.72 s |
| `vo_darn_hardbrass` | darnell | It's going to be hard to keep the brass away from you after this operation. | human; m05_bio, Darnell +use; original 2.76 s |
| `vo_darn_sndtort` | darnell | [grim] Sounds like they tortured the information out of the marines from what I heard. | human; m05_bio; original 2.92 s |
| `vo_darn_overdef` | darnell | Dekard, over here, this defense turret is ready for you! | human; m06_mcc; original 2.6 s |
| `vo_darn_wasted` | darnell | Holy shit, Dekard, I almost wasted you. Let's get to the speeder hanger! | human; m06_mcc; original 3.48 s |
| `vo_darn_notime` | darnell | [shouting] No time to chat now! | human; m06_mcc, Darnell +use; original 1.0 s |
| `vo_darn_getmv` | darnell | [shouting] Let's get moving! | human; m06_mcc, Darnell +use; original 0.8 s |
| `vo_darn_comeon5` | darnell | [shouting] Come on! | human; m06_mcc, Darnell +use; original 0.65 s |
| `vo_darn_reactcrit` | darnell | If those reactors go critical; it's gonna blow a crater in this place a half mile wide. | human; m07_race; plays by radio; original 3.65 s |
| `vo_darn_ihopeshipt` | darnell | [sad] I hope everybody got out before the ship went up. | helmet; m07_race; plays by radio; original 2.0 s |
| `vo_darn_haulassdeklk` | darnell | Haul ass Dekard, the locks are closing! | helmet; m07_race; plays by radio; original 1.86 s |
| `vo_darn_gettocryo` | darnell | Get to the Cryogenics facility as fast as possible Dekard! | helmet; m07_race; plays by radio; original 2.65 s |
| `vo_darn_sargeem` | darnell | Sarge, I've got residual EM interference wrecking havoc with my guidance systems. Me and the rest of Anchor squad are taking the secondary approach vector. | helmet; m07_race; plays by radio; original 6.75 s |
| `vo_darn_shitlock` | darnell | Shit, the lock is closed! Dekard didn't make it! | helmet; m07_race; plays by radio; original 2.48 s |
| `vo_darn_harvest` | darnell | [shouting] Harvester! | helmet; m07_race; original 0.88 s |
| `vo_darn_wealmost` | darnell | We're almost to the Cryogenics facility, ETA three minutes. | helmet; m07_race; plays by radio; original 3.0 s |
| `vo_darn_lookout2` | darnell | [shouting] Look out! | helmet; m07_race; original 0.74 s |
| `vo_darn_private` | darnell | [cocky] This a private party or is anyone invited? | human; m08_cryo; plays by radio; original 1.95 s |
| `vo_darn_aliveprime` | darnell | Alive and Prime-Time, Tak. It was tough ride, though, we lost a few men en route. We've already split formation, and my fireteam's already headed your way | helmet; m08_cryo; plays by radio; original 7.34 s |
| `vo_darn_whatmattb` | darnell | [cocky] What's the matter, boys? Things get a little drafty and you come crying to Uncle Darnell. So, you gonna thank me now, or later. | human; m08_cryo; plays by radio; original 6.2 s |
| `vo_darn_solaterthn` | darnell | [sarcastic] So... later then. | human; m08_cryo; plays by radio; original 1.7 s |
| `vo_darn_therecryoc` | darnell | There... the cryocene should be clearing. | helmet; m08_cryo; plays by radio; original 2.05 s |
| `vo_darn_noprobfiretm` | darnell | No problem, my fireteam is moving ahead, we should meet up shortly | helmet; m08_cryo; plays by radio; original 3.32 s |
| `vo_darn_holyshitcold` | darnell | [laughs] Holy shit is it cold in here. Dekard, I guess it's your turn to save my ass. Damn, karma's a bitch. Now, don't go thinking that - What the hell is that? | human; m08_cryo; plays by radio; original 9.13 s |
| `vo_darn_die` | darnell | [screams in agony] Arrrghh! | helmet; m08_cryo; original 0.95 s |

#### Awakening Strauss re-voiced (25 clips, 2918 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `vo_strauss_muff` | strauss | [strong German accent] [shouting] Is someone there? Release me at once! I am far too valuable to be left in here. | tube; m04_prison; the original has no words: openQ4 text, muffled by the tube preset; original 4.31 s |
| `vo_strauss_muffled` | strauss | [strong German accent] [frustrated] Get me out of this... this contraption! | tube; m05_bio; the original has no words: openQ4 text, muffled by the tube preset; original 2.35 s |
| `vo_strauss_allthat2` | strauss | [strong German accent] [indignant] After all of that, you plan on just leaving me behind? | human; m05_bio; original 2.93 s |
| `vo_strauss_gratitude` | strauss | [strong German accent] Thank you Sergeant, you have my gratitude. | human; m05_bio; original 2.49 s |
| `vo_strauss_dobypass` | strauss | [strong German accent] What are you doing, bypassing the Strogg systems is quite inefficient | human; m05_bio; original 3.98 s |
| `vo_strauss_stepas` | strauss | [strong German accent] Step aside. | human; m05_bio; original 0.98 s |
| `vo_strauss_infutur` | strauss | [strong German accent] In the future, you should proceed directly to the maintenance cycle | human; m05_bio; original 2.99 s |
| `vo_strauss_execcmd` | strauss | [strong German accent] From there you can execute any command without tripping the security lockouts. | human; m05_bio; original 3.26 s |
| `vo_strauss_confmak` | strauss | [strong German accent] I was captured while trying to disable the Tetranode with my squad. I wonder what happened to Corporal Kane, he was confronted by the Makron. | human; m05_bio; original 6.22 s |
| `vo_strauss_nevepredict` | strauss | [strong German accent] This should have never happened, we could have never predicted that another Makron would appear so quickly. | human; m05_bio; original 4.18 s |
| `vo_strauss_sqlist` | strauss | [strong German accent] My squadmates should have listened to me when I said I needed more protection. | human; m05_bio; original 3.2 s |
| `vo_strauss_whatdata` | strauss | [strong German accent] What data? | human; m05_bio; original 0.79 s |
| `vo_strauss_nowisee` | strauss | [strong German accent] Now I see why they sent an entire squad to get me, I'm the only one who has a chance of getting into that data. You must get me back to the Hannibal quickly. | human; m05_bio; original 7.29 s |
| `vo_strauss_obvcap` | strauss | [strong German accent] That creature was obviously capable of downloading data from humans into the Nexus. | human; m05_bio; original 3.85 s |
| `vo_strauss_revealnex` | strauss | [strong German accent] Anybody successfully connected to that equipment would instantly reveal any key information to the Nexus, and therefore to every Strogg. | human; m05_bio; original 6.69 s |
| `vo_strauss_iassure` | strauss | [strong German accent] I assure you, being connected into the Nexus in that way would not be pleasant. | human; m05_bio; original 3.85 s |
| `vo_strauss_trunklines` | strauss | [strong German accent] [frustrated] Trunklines from the Nexus were visible in that room, we were so close. | human; m05_bio; original 3.53 s |
| `vo_strauss_workingondata` | strauss | [strong German accent] I've been working on the data decryption since my rescue, it took me the better part of a day, but I've finished the decryption algorithms. | human; m06_mcc; original 6.22 s |
| `vo_strauss_somuchdat` | strauss | [strong German accent] There is so much data, it could take weeks to fully decode, but, as you can see here, we have every available CPU dedicated to the task. | human; m06_mcc; original 6.83 s |
| `vo_strauss_thatsaid` | strauss | [strong German accent] That said, some of the decrypted information has already proven useful in outlining our next major offensive against the Nexus. | human; m06_mcc; original 5.97 s |
| `vo_strauss_likehelp` | strauss | [strong German accent] I would like to help the decryption effort, but my skills are required for the upcoming Nexus assault, it cannot succeed without my assistance. | human; m06_mcc; original 6.8 s |
| `vo_strauss_leftdecrypt` | strauss | [strong German accent] I've left the decryption algorithms with Sci-Tech. Find your Technician, Tak. He is the only one at Sci-Tech with the intellect to finish the work I've begun. Good luck. | human; m06_mcc; original 8.54 s |
| `vo_strauss_itoldcmdint` | strauss | [strong German accent] I've told command time and time again, it's intellect that will win this war | human; m06_mcc; original 3.99 s |
| `vo_strauss_youshouldcmd` | strauss | [strong German accent] You should be commended for your skills Sergeant, had I succumbed to the Strogg, this war would be over | human; m06_mcc; original 4.81 s |
| `vo_strauss_waitingrh` | strauss | [strong German accent] I'm waiting on the rest of Rhino squad for our Nexus briefing, it was good to meet you Sergeant Chase | human; m06_mcc; original 4.37 s |
