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
| Multiplayer announcer: missing events | 52 | 589 | required, recorded 30 November | the openQ4 announcer (designed) |
| Multiplayer announcer: optional calls | 10 | 145 | optional, recorded 30 November | the openQ4 announcer (designed) |
| Multiplayer announcer: mode and modifier names | 21 | 215 | optional, recorded 30 November | the openQ4 announcer (designed) |
| Multiplayer announcer: end-game award names | 10 | 90 | optional, recorded 30 November | the openQ4 announcer (designed) |
| Multiplayer announcer: stock set re-voiced | 70 | 988 | required, decided 30 November | the openQ4 announcer (designed) |
| Multiplayer announcer: events found 30 November | 29 | 550 | optional, recorded 30 November | the openQ4 announcer (designed) |
| Multiplayer announcer: Horde (in development) | 21 | 270 | required for Horde, recorded 30 November | the openQ4 announcer (designed) |
| Multiplayer announcer: countdowns, Horde fight and gaps | 31 | 408 | required/optional, recorded 2 December | the openQ4 announcer (designed) |
| Multiplayer quick chat | 16 | 156 | optional | a Marine and a Strogg player voice |
| Awakening Valkaryne re-voiced | 37 (+6 sound effects) | 723 | required (2 optional), decided 28 November | the Valkaryne (designed, machine) |
| Awakening Darnell re-voiced | 165 | 7,161 | required, decided 28 November | Darnell (designed) |
| Awakening Strauss re-voiced | 25 | 2,918 | required, decided 29 November | Strauss (designed) |
| Awakening Tak re-voiced | 365 | 19,644 | required, decided 29 November | Tak (designed), 138 lines through retail's radio |
| Awakening Markswell re-voiced | 189 | 13,267 | required, decided 29 November | Markswell (designed), 105 lines through retail's radio |
| Awakening Mitchell re-voiced | 72 | 3,051 | required, decided 29 November | Mitchell (designed), 11 lines through retail's radio |
| Awakening Navajas re-voiced | 120 | 5,651 | required, decided 29 November | Navajas (designed), 22 lines through retail's radio |
| Awakening Dekard re-voiced | 12 | 504 | required, decided 29 November | Dekard (designed), 3 lines through retail's radio |
| Awakening Rose re-voiced | 17 | 1,085 | required, decided 30 November | Lieutenant Rose (designed), every line through retail's radio; 6 openQ4 originals |
| **Required** | **1,172** | **57,286** | | |
| **Everything** | **1,260 (+6 sound effects)** | **58,473** | | |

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
-0.8 dBFS. **Since 29 November** every line the radio plays (32, plus his
death cry and the two unplayed race lines, 35 in all) goes through
[retail Quake 4's radio](#retail-quake-4s-radio) instead, re-processed from
the same takes; `helmet` is no longer used.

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

## Tak re-voiced

**Decision (the user, 29 November 2026).** Tak, the squad's Sci-Tech and the
expansion's main speaker, gets a new voice for every line he has: all 365, the
364 the alpha recorded and `vo_tak_tre_needocver`, which it never did. The
character brief is [The Awakening's characters](awakening-characters.md#tak);
his radio lines go through [retail Quake 4's radio](#retail-quake-4s-radio).

### The voice

The profile is `voices.tak` in the line list. The user designed the voice in
the ElevenLabs app; the account lists it as `generated`, which
`elevenlabs_voice.py voice` checks before recording its id.

- **Description** (498 characters, the user's final text): "Bright,
  quick-witted American soldier of east Asian descent in his mid-twenties,
  his squad's tech specialist and resident genius. Light, clear tenor, eager
  and articulate; rattles off long technical explanations with genuine delight
  and exact jargon, never sounding like an announcer. Snaps into crisp,
  clipped callouts under fire. Easily awed, more wide-eyed wonder than anger;
  warm, loyal and modest underneath, with a teasing sense of humor. Clean
  studio recording, no music or background noise."
- **Preview text** (387 characters): original lines in his two registers, the
  eager explainer and the clipped callout, not the game's dialogue.
- **Speech:** `eleven_v3`, stability 0.5, similarity 0.8, speed 1.05 (the
  alpha's take runs 4.6 words a second).
- **Performance tags** on 144 lines: `[shouting]` on exclaimed barks of
  five words or fewer; effort and death tags on his three wordless lines; and
  moods where the scene asks: wonder in Cryofac (`[in awe]`, `[curious]`),
  delight at the Nexus data and the walkers (`[excited]`), horror in the bio
  labs (`[horrified]`, `[disgusted]`), panic as the cryocene floods, `[sad]`
  for Darnell, `[teasing]` for Navajas. Captions keep the original text; a
  few spoken texts fix the script's typos ("Good solider") or speak its
  breaks.

### How his lines play

Each line's preset follows the way it reaches the player (the inventory reads
every script, openQ4's own included):

- **Dry (`human`), 227 lines:** everything spoken face to face, from the
  trenches to his death in Cryofac.
- **Radio, 138 lines:** the 76 a `func_radiochatter` plays (the Nexus
  download in m02, the air battle in m03, guiding Dekard to Strauss in m04-m05,
  the races in m07), the four tracking calls openQ4's m05 repair plays, and the
  unplayed lines whose scene is on the radio (m03's vector callouts, m05's and
  m07's calls, m06's calls to Sci-Tech).
- **Both:** `vo_tak_ltsgo2` and `vo_tak_thatalarmb` are spoken face to face in
  one place and played by radio in another, so they install dry with radio
  copies (`oq4_<name>_radio`), which the radio plays.
- **Static:** `vo_tak_almostdown` and `vo_tak_thatdatserious` break up as the
  Nexus guardian arrives, as the script writes them; their radio takes turn the
  marked words into crackle.

### Generating

`speak --takes 3` produced 1,095 takes (58,932 characters) on the paid plan,
one take of every line before the next, so a credit stop would have left whole
sets. Each line's take is the one nearest the alpha's in length
(`.tmp/voice/tak/picks.json`; a listening pass can change it): chosen takes
run a median 1.04 times the original's length, 0.50-2.34, the extremes his
wordless efforts and one-word barks. A sweep of every take found none silent
or cut short; 31 chosen takes, all shouted barks, reach full scale in the
generated audio itself.

Lip sync and alignment are Darnell's (local alignment, the original visemes
retimed per word); a radio line's words start after its key-up, which install
allows for. The installed takes run 0.39-18.76 s, 17.0 minutes in all, at
-13.9 to -9.3 dBFS while speaking (the radio lines are the hotter ones, as
retail's are), peaks -5.0 to -0.5 dBFS.

### In the game (29 November 2026)

- **Audio.** 367 Ogg Vorbis files under `sound/vo_openq4/tak/`, 14.4 MB: a
  take for each of his 365 lines and the radio copies of the two played both
  ways. `pak3.pk4` grows from 13.5 to 27.6 MB. `install` now writes a long
  take in blocks (handed a 10 s take in one write, libvorbis overflowed its
  stack on Windows), and leaves a take whose processed audio has not changed
  alone, since every Vorbis encode draws a new stream serial.
- **Declarations.** `sound/openq4_tak.sndshd` declares `oq4_<name>` for each
  line and `oq4_<name>_radio` for the two copies; `lipsync/openq4_tak.lipsync`
  gives each line its caption and retimed visemes, and each copy its caption
  (`subtitle/oq4_<name>_radio`). Both files are pak3's required files.
- **The swap** is Darnell's (`ContentRepairs.inl`, "Re-voiced characters"),
  with its own setting, `g_awakeningTakVoice`, saved and on by default. The
  radio path (`Awakening_RecordedLine`) asks `Awakening_RevoicedRadio`, which
  prefers a line's radio copy; the key swap at spawn loads that copy and its
  caption with the level, so the radio never loads them late.

Validation, on a hidden Windows x64 runtime built from this tree
(`.tmp/runtime/awakening-tak`, its own savepath), no sound device
(`ALSOFT_DRIVERS=null`), `s_showStartSound`, `s_logSpeech`, `fas_debug`, the
setting given on every launch (it is saved, so a probe that turns it off
would otherwise leave it off for the next):

| Probe | Result |
| --- | --- |
| `tak_m04` | In the prison, `openq4_testSpeak tak` plays `oq4_vo_tak_hangonlord` and `oq4_vo_tak_thatalarmb` face to face as dialogue with captions; the map's own scene plays `oq4_vo_tak_dekletmstrg`. The radio plays `oq4_vo_tak_thatalarmb_radio` (its copy, authored caption) and `oq4_vo_tak_keepmovdek`. No new warnings. |
| `tak_m04off` | `g_awakeningTakVoice 0`: the same calls play the alpha's `vo_tak_*`, on the radio too. |
| `tak_m04static` | The two lines that break up into static play their radio takes, with captions. (On m02's own radio the probe stalls as the level starts, before any line; the radio path is the same.) |
| `tak_m03` | The air battle's radio plays `oq4_vo_tak_hol60inb` and `oq4_vo_tak_flyers9oclock`. |
| `tak_m05` | openQ4's tracking repair plays `oq4_vo_tak_gotalok`; the mission's radio plays `oq4_vo_tak_moving5`. |
| `tak_m08` | In Cryofac, `oq4_vo_tak_lookathis`, the map's own `oq4_vo_tak_wedefrt` and his death cry (`oq4_vo_tak_die`) play face to face. |

`tools/tests/voice_generation_lines.py` checks his 365 entries, each installed
take and copy, their declarations and captions, his setting, the radio path's
preference for copies, and that the radio preset carries retail's measured
curve, drive, correction and keys.

**Limits.**

- Nothing has been listened to: the takes, the picks, the lip sync and the
  radio are measured, not heard. 31 chosen takes, all shouted barks, reach full
  scale in ElevenLabs' own output.
- About 60 radio lines of the alpha's actors (Vansen 31, marines, Fox
  squad, pilots) are still dry; openQ4 ships none of their
  recordings, so the effect would have to be applied as the game plays them.
  Markswell's 50, Mitchell's 10 and Navajas's 16 went through the radio
  with their re-voices.
- openQ4's voices are not flagged `SSF_VO` (it follows the `sound/vo/` path);
  the dialogue path and the radio channel already route them as voice.
- A save keeps the keys its level started with.
- Vulkan, Linux and macOS were not run.

## Markswell re-voiced

**Decision (the user, 29 November 2026).** Lieutenant Markswell, Falcon's
commander and the voice that carries the campaign's radio from m05 to the
end, gets a new voice for all 189 of his lines. The character brief is
[The Awakening's characters](awakening-characters.md#lieutenant-markswell).
His three m01 draft lines (`vo_4_2_11` to `vo_4_2_13`, the battle radio
group) are not part of this: they have no place in the shipped maps yet.

### The voice

The profile is `voices.markswell`. The user designed the voice in the
ElevenLabs app from the description below, unchanged; the account lists it as
`generated`.

- **Description** (460 characters): "Calm, authoritative African American
  officer in his late thirties, a platoon commander who briefs his men in
  clear, complete sentences and is obeyed without ever raising his voice.
  Warm, firm baritone in a middle register; measured, even pace and crisp
  diction that stays clear over a field radio. Dry wit under pressure,
  generous with praise, unshakable even in chaos: a leader who believes in his
  people. Clean studio recording, no music or background noise."
- **Preview text** (344 characters): original lines in his registers, the
  briefing, the escalating order, the praise, the radio call.
- **Speech:** `eleven_v3`, stability 1.0, similarity 0.8, speed 1.0 (the
  alpha's take runs an even 4.4-4.5 words a second). Stability 1.0 because at
  0.5 Strauss's accent drifted; Markswell's delivery is even by design.
- **Performance tags** on 64 lines: `[shouting]` on exclaimed barks of five
  words or fewer, and moods where the scene asks: `[dry]` and `[wry]` for his
  briefing wit, `[stern]` and `[exasperated]` as his orders to Dekard escalate,
  `[reassuring]` for Dekard's first command, `[grim]` for the bad news,
  `[urgent]` for the endgame countdown, `[regretful]` for his last apology.
  Captions keep the original text; spoken texts fix the script's typos
  ("destoryer", "topshide", "Sargeant").

### How his lines play

- **Radio, 105 lines:** the 69 a `func_radiochatter` plays (the gunship's
  battle in m03, m05's evacuation, and everything from the races to the
  facility's last minute), the unplayed m03 gunship calls, and his unplayed
  calls for the squad in m01 and to the hangar in m06.
- **Dry (`human`), 84 lines:** the briefings and everything face to face,
  including his talk replies.
- **Static:** `vo_marks_dekemclear` (m09) breaks in through the clearing
  interference and drops out on its last word, as the script writes it.

### Generating

`speak --takes 3` produced 567 takes (39,801 characters) on the paid plan, a
whole pass at a time. Each line's take is the one nearest the alpha's in
length (`.tmp/voice/markswell/picks.json`): a median 1.05 times the original,
0.73-2.38, the longest his two- and three-word barks. A sweep found no take
silent or cut short; 36 chosen takes, the shouted orders, reach full scale in
the generated audio itself. The installed takes run 0.64-17.80 s, 11.7 minutes
in all, at -12.8 to -9.4 dBFS while speaking, peaks -3.7 to -0.5 dBFS.

### In the game (29 November 2026)

- **Audio.** 189 Ogg Vorbis takes under `sound/vo_openq4/markswell/`, 9.6 MB,
  declared in `sound/openq4_markswell.sndshd` with captions and retimed visemes
  in `lipsync/openq4_markswell.lipsync` (both pak3's required files).
- **The swap** is the re-voiced characters' table in `ContentRepairs.inl`,
  fourth row, with its own setting, `g_awakeningMarkswellVoice` (saved, on).
  The alpha misspells eight of his line names (`vo_makrs_`, `vo_mairs_`,
  `vo_mark_tre_`, `vo_markswell_`): the declaration's speaker tag decides whose
  line it is, so they are his too.

Validation, hidden Windows x64 runtime from this tree
(`.tmp/runtime/awakening-tak`, savepath `.tmp/voice/markswell/save`), no sound
device, the setting given on every launch:

| Probe | Result |
| --- | --- |
| `mk_m04` | In the prison, `openq4_testSpeak markswell` plays `oq4_vo_marks_dekholdpos` face to face with its caption; the radio plays `oq4_vo_marks_dekstatus`. |
| `mk_m04off` | `g_awakeningMarkswellVoice 0`: the same calls play the alpha's `vo_marks_*`. |
| `mk_m03` | The gunship's radio plays `oq4_vo_marks_dekgbelly` and `oq4_vo_marks_dektakedest`. (His briefing entity is gone once the skipped cinematic ends.) |
| `mk_m08` | Cryofac's radio plays `oq4_vo_marks_falconsqkn`, loaded late: he has no entity in the map to precache it, as the alpha's own absent speakers' radio lines load late. |
| `mk_m09` | The facility's radio plays `oq4_vo_marks_dekemclear` (the static call) and `oq4_vo_marks_30sec`. |

**Limits.** Nothing has been listened to. A radio line from a speaker with no
entity in the map loads when it first plays, in either voice. The rest are
Tak's: a save keeps its level's keys; Vulkan, Linux and macOS were not run.

## Mitchell re-voiced

**Decision (the user, 29 November 2026).** Private Mitchell, Falcon's medic on
his first tour, gets a new voice for all 72 of his lines, from the dropship
crash to his death at the Pain Lord's machine in m05. The character brief is
[The Awakening's characters](awakening-characters.md#mitchell).

### The voice

The profile is `voices.mitchell`. The user designed the voice in the
ElevenLabs app; the account lists it as `generated`.

- **Description** (the user's text): "A young American army medic in his early
  twenties, on his first tour, frightened but always moving forward.
  Soft-spoken, sincere light baritone: low and gentle when calm, boyish and
  earnest, plain and polite, full of worried questions. When afraid his pitch
  jumps sharply and his words tumble out fast and breathless. Treating the
  wounded, he steadies into a quiet, clinical, reassuring calm. Compassionate
  and honest, never macho or brash. Clean studio recording, no music or
  background noise."
- **Preview text:** original lines across his range: the clinical calm with a
  patient, the fear rising, the resolve.
- **Speech:** `eleven_v3`, stability 0.5, similarity 0.8, speed 1.05.
  Stability 0.5, not Markswell's 1.0: his brief asks for the squad's biggest
  climb from calm (138 Hz) to alarm (284 Hz), which 1.0 flattens. The drift
  Strauss showed at 0.5 was away from a German accent; an American one is the
  model's own.
- **Performance tags** on 33 lines: `[shouting]` on short exclaimed barks;
  pain and death tags on his three wordless lines and his strain at the
  machine; and moods where the scene asks: `[nervous]` and `[frightened]`
  going down into bio-processing, `[horrified]` at what the Strogg do there,
  `[calm]` for his patient reports, `[sad]` for the marines he cannot save,
  `[desperate]` at the machine.

### How his lines play

- **Radio, 11 lines:** the ten a `func_radiochatter` plays (the gunship's
  cargo fire in m03, the prison doors in m04, the field generator in m05) and
  his unplayed gunship call "Whoa, cargo fire!".
- **Dry (`human`), 61 lines:** everything face to face. In m05 he speaks as
  `$redshirt2`, and as `$mitchell_to_die` in his death scene; both carry his
  keys, so both swap.

### Generating

`speak --takes 3` produced 216 takes (9,153 characters) on the paid plan.
Each line's take is the one nearest the alpha's in length
(`.tmp/voice/mitchell/picks.json`): a median 1.13 times the original,
0.82-2.09, the longest his broken-off half sentences and one-word calls. A
sweep found no take silent or cut short; 11 chosen takes, his shouts and
screams, reach full scale in the generated audio itself. The installed takes
run 0.64-6.00 s, 2.5 minutes in all, at -12.9 to -10.5 dBFS while speaking,
peaks -3.8 to -0.5 dBFS, 2.4 MB.

### In the game (29 November 2026)

- **Audio.** 72 Ogg Vorbis takes under `sound/vo_openq4/mitchell/`, declared in
  `sound/openq4_mitchell.sndshd` with captions and retimed visemes in
  `lipsync/openq4_mitchell.lipsync` (pak3's required files).
- **The swap** is the re-voiced characters' table, fifth row, with its own
  setting, `g_awakeningMitchellVoice` (saved, on).

Validation, hidden Windows x64 runtime from this tree
(`.tmp/runtime/awakening-tak`, savepath `.tmp/voice/mitchell/save`), no sound
device, the setting given on every launch:

| Probe | Result |
| --- | --- |
| `mt_m05` | In bio-processing, `$redshirt2` (Mitchell until his death scene) plays `oq4_vo_mitch_nahafraid` face to face and `$mitchell_to_die` his death cry, `oq4_vo_mitch_arrrg`; the radio plays `oq4_vo_mitch_dektryblow`. No new warnings. |
| `mt_m05off` | `g_awakeningMitchellVoice 0`: the same calls play the alpha's `vo_mitch_*`. |
| `mt_m03` | The gunship's radio plays `oq4_vo_mitch_damnrazor` and the unplayed `oq4_vo_mitch_whoacargo`. |

**Limits.** Nothing has been listened to. The rest are Tak's: a save keeps
its level's keys; Vulkan, Linux and macOS were not run.

## Navajas re-voiced

**Decision (the user, 29 November 2026).** Private Navajas, Falcon's
demolitions expert, gets a new voice for all 120 of his lines, from his cold
welcome in m01 to his death on the Valkaryne's egg transport in m09. The
character brief is [The Awakening's characters](awakening-characters.md#navajas).

### The voice

The profile is `voices.navajas`. The user designed the voice in the
ElevenLabs app; the account lists it as `generated`.

- **Description** (the user's text): "A hardened American combat engineer in
  his mid-thirties, an explosives specialist who has buried too many friends
  and keeps strangers at arm's length. Deep, dark, smooth low baritone, the
  lowest and flattest voice in his unit; dry, cold and controlled, a little
  weary. Formal, clipped, complete sentences; contempt carried by
  understatement and cutting sarcasm, never volume. Pushed past his limit, the
  control cracks into raw, reckless fury. Clean studio recording, no music or
  background noise."
- **Preview text:** original lines across his range: the cold formality, the
  charge ritual, the sarcasm, the break.
- **Speech:** `eleven_v3`, similarity 0.8, speed 1.0. His brief asks for
  steady generation with a voice that can crack, so the profile runs at
  stability 1.0 and 13 lines override it to 0.5: his temper at the m03 feeder
  and his rage after Tak's death through m09. Lines can now carry their own
  `voice_settings`, which `speak` applies over the profile's.
- **Performance tags** on 50 lines: `[shouting]` on short exclaimed barks; the
  death tag on his last cry; `[cold]`, `[dismissive]` and `[sarcastic]` for
  his welcome to Dekard; `[grudging]` and `[sincere]` as he comes round;
  `[sad]` for Darnell; `[angry]` and `[furious]` for the rage. Spoken texts fix
  the script's slips ("with our without", "ressurect", "solider").

### How his lines play

- **Radio, 22 lines:** the 19 a `func_radiochatter` plays (his charges in m01
  and m04, the gunship's munitions bay in m03, the races) and three unplayed
  lines whose scene is on the radio (his m03 countdown outburst and missile
  jibe, a race warning).
- **Dry (`human`), 98 lines:** everything face to face, including the six m08
  charge lines whose declarations name a folder that does not exist (openQ4's
  repairs remap them to their takes; the new declarations name the new takes)
  and the m09 lines its script leaves commented out.

### Generating

`speak --takes 3` produced 360 takes (16,953 characters) on the paid plan.
Each line's take is the one nearest the alpha's in length
(`.tmp/voice/navajas/picks.json`): a median 1.04 times the original,
0.69-1.95. A sweep found every take distinct, none silent or cut short, and,
unlike the other voices, no chosen take reaching full scale: his low, flat
delivery stays well inside it. The installed takes run 0.56-8.32 s, 4.8
minutes in all, at -13.5 to -9.3 dBFS while speaking, peaks -3.7 to
-0.5 dBFS, 4.5 MB.

### In the game (29 November 2026)

- **Audio.** 120 Ogg Vorbis takes under `sound/vo_openq4/navajas/`, declared in
  `sound/openq4_navajas.sndshd` with captions and retimed visemes in
  `lipsync/openq4_navajas.lipsync` (pak3's required files).
- **The swap** is the re-voiced characters' table, sixth row, with its own
  setting, `g_awakeningNavajasVoice` (saved, on). His m08 charge lines reach
  the new takes through the speech path, which asks the re-voice before the
  repair that remapped the missing folder.

Validation, hidden Windows x64 runtime from this tree
(`.tmp/runtime/awakening-tak`, savepath `.tmp/voice/navajas/save`), no sound
device, the setting given on every launch:

| Probe | Result |
| --- | --- |
| `nv_m08` | In Cryofac he plays `oq4_vo_nava_sorryserg`, the first charge line `oq4_vo_nava_herewegset2` and the rage line `oq4_vo_nava_notwaitsrg` face to face with captions. |
| `nv_m08off` | `g_awakeningNavajasVoice 0`: the same calls play the alpha's `vo_nava_*`. |
| `nv_m03` | The gunship's radio plays `oq4_vo_nava_feedjam` and the unplayed outburst `oq4_vo_nava_isaidon3`. |
| `nv_m04` | The prison radio plays `oq4_vo_nava_wearecls`. |
| `nv_m01` | In the trenches, where he wears Darnell's persona, he plays `oq4_vo_nava_supplyahd`. The other warnings in the window are the map's own, as in earlier m01 probes. |

**Limits.** Nothing has been listened to. The rest are Tak's: a save keeps
its level's keys; Vulkan, Linux and macOS were not run.

## Dekard re-voiced

**Decision (the user, 29 November 2026).** Sergeant Dekard, the player, gets
a new voice for all 12 of his lines, so the squad's sergeant sounds like one
man beside his re-voiced squad. The character brief is
[The Awakening's characters](awakening-characters.md#dekard-chase).

### The voice

The profile is `voices.dekard`. The user designed the voice in the ElevenLabs
app from the description below, unchanged; the account lists it as
`generated`.

- **Description** (436 characters): "Laconic, battle-hardened American Marine
  sergeant in his late thirties, a veteran who survived the invasion of Earth
  and now leads his first squad. Even, mid-low baritone, warm but reserved;
  short, plain sentences and clean radio procedure. Authority without ever
  barking: quiet confidence, a shrug in the voice when praised, steady under
  fire. Never swears, never raises his voice. Clean studio recording, no music
  or background noise."
- **Speech:** `eleven_v3`, stability 1.0 (his brief asks for an even,
  understated voice), similarity 0.8, speed 1.0. Moods on six lines: `[grim]`
  for Mitchell's death report, `[dry]`, `[concerned]` as Tak's signal drops,
  `[firm]` for his three lines standing up for Kain.

### How his lines play

- **Radio, 3 lines:** his m02 calls to Tak, which a `func_radiochatter` plays.
- **Dry (`human`), 9 lines:** his m04-m05 cinematic lines use retail's
  `aiSpeakComlink`, which only plays the wrist-com animation around an
  ordinary face-to-face line; his m06 lines to the marine about Kain
  (`vo_7_6_*`) are unplayed. The content declares no lip sync for those three,
  so `install` now gives such a line its own caption and mouth shapes from its
  words' letters.

### Generating

`speak --takes 3` produced 36 takes (1,512 characters). Each line's take is
the one nearest the alpha's in length: a median 1.00 times the original,
0.92-1.28.

### In the game (29 November 2026)

- **Audio.** 12 Ogg Vorbis takes under `sound/vo_openq4/dekard/`, declared in
  `sound/openq4_dekard.sndshd` with captions and retimed visemes in
  `lipsync/openq4_dekard.lipsync` (pak3's required files).
- **The swap** is the re-voiced characters' table, seventh row, with its own
  setting, `g_awakeningDekardVoice` (saved, on).

Validation, hidden Windows x64 runtime from this tree, no sound device, the
setting given on every launch:

| Probe | Result |
| --- | --- |
| `dk_m04` | In the prison cinematic, his wrist-com line plays `oq4_vo_dek_taktube` face to face; the radio plays `oq4_vo_dek_rptlattrans` (an m02 line played here, so it loads late, as the alpha's does). |
| `dk_m05` | After the Pain Lord, `oq4_vo_dek_wegotstrss` and `oq4_vo_dek_taknavast` play face to face. |
| `dk_m05off` | `g_awakeningDekardVoice 0`: the same calls play the alpha's `vo_dek_*`. |

A trap found here: a target-only build (`compile openQ4-client_x64
game_x64`) refreshes `builddir/content/baseoq4/game_x64.dll`; the copy in
`builddir/baseoq4/` follows only a full build, so a runtime staged from it can
carry a stale game module. Stage the game module from the build output.

**Limits.** Nothing has been listened to.

## Meakim re-voiced

**Decision (the user, 30 November 2026).** Private Meakim of Fox squad, who
meets Falcon in the prison (m04), gets a new voice for his full set: his 7
recorded lines, and openQ4 lines in his voice for every sound the game asks
of him that the alpha never gave. The character brief is
[The Awakening's characters](awakening-characters.md#private-meakim).

### The voice

The profile is `voices.meakim`. The user designed the voice in the ElevenLabs
app from the description below, unchanged; the account lists it as
`generated`.

- **Description** (472 characters): "An American soldier in his mid-twenties,
  a rank-and-file private who has been pinned down for hours and copes by
  cracking jokes about it. Low, husky, slightly raspy voice, laid-back and
  quiet rather than loud; quick, mumbled, conversational delivery with a dry
  deadpan wit and a tired smirk you can hear. Gallows humour, never panicked,
  unimpressed by danger, sincere when it counts. Neutral American accent, no
  drawl. Clean studio recording, no music or background noise."
- **Speech:** `eleven_v3`, stability 0.5 (as Darnell and Tak, for the wry
  lines), similarity 0.8, speed 1.0, a mood tag on every line.

### What the game asks of him

`sq2_marine_2` (`char_marine_prison1`) has no persona, and retail's
`char_marine` gives him no voice set, so in the alpha he made no sound beyond
his scripted lines; no retail voice speaks for him. What the player can
reach:

- **Scripted lines, 4:** the Fox meeting, "Excellent.", his wrist-com report
  to Rose (retail's `aiSpeakComlinkWait`, a face-to-face line with the com
  animation) and his directions to the door.
- **Talk replies, 3, never played:** the map gives him
  `lipsync_talk_primary`, `_secondary` and `_loop_1`, but his class says
  `talks 0` and he is scripted from his first appearance to his removal, so
  `idAI::TalkTo` always answers as busy, and he had no busy replies. His three
  replies become `lipsync_busy_1` to `_3`, in their order; openQ4 adds a
  fourth, `vo_fox2_enjoyview`.
- **Friendly fire:** `idAI::AnnounceFriendlyFire` speaks `lipsync_checkfire`
  when the player shoots him; three new lines.
- **Pain:** the player's splash damage plays a pain animation, which speaks
  `lipsync_pain`; three new lines.
- **Not given:** death, new-enemy calls and kill calls. He never fights and
  the player's damage to a squadmate is zero, so nothing would play them.

### Generating

A voice test of four lines (two takes each) first; then `speak --takes 3` for
all 14, 42 takes and 2,802 characters with the test's takes kept. The recorded
lines take the take nearest the alpha's length, a median 1.17 times the
original (1.09-1.53: the alpha's Meakim is quick, about 4.8 words a second),
the new lines the median-length take; one clipped pain take was passed over.
The account cannot use Forced Alignment, so word timings come from the speech
request (`align` locally).

### In the game (30 November 2026)

- **Audio.** 14 Ogg Vorbis takes under `sound/vo/awakening/meakim/` in the
  English language pack, declared in pak3's `sound/openq4_meakim.sndshd`,
  with captions and mouth shapes in `lipsync/openq4_meakim.lipsync` (the new
  lines' built from their letters).
- **The swap** is the re-voiced characters' table, eighth row, with its own
  setting, `g_awakeningMeakimVoice` (saved, on).
- **His keys** are rows of the dialogue-key table (`awakeningDialogueKeys`,
  m04, `sq2_marine_2`). A row may now name a line openQ4 recorded only in a
  new voice: it asks for the line in its speaker's voice, so with his setting
  at 0 those keys are not given and he stays silent as the alpha has him. The
  map's media precache loads such lines with the level.

Validation, hidden Windows x64 runtime from this tree (`.tmp/runtime/awakening-meakim`),
no sound device, the setting given on every launch, `openq4_testSpeak
sq2_marine_2 <key>` in m04:

| Probe | Result |
| --- | --- |
| `mk_m04on` | His 7 scripted and talk keys, `lipsync_busy_1`-`4`, `lipsync_checkfire1`-`3` and `lipsync_pain1`-`3` play `oq4_vo_fox2_*` with captions; no late loads. |
| `mk_m04off` | `g_awakeningMeakimVoice 0`: his lines and busy replies 1-3 play the alpha's `vo_fox2_*`; busy 4, friendly fire and pain are not given. |

**Limits.** Nothing has been listened to. The player's use of him reaching
the busy replies follows from `idAI::GetTalkState` (scripted means busy); the
probes speak the keys directly, since no test synthesises input. Pappas
(`sq2_marine_3`) has the same unreachable talk replies and is not changed here.

## Rose re-voiced

**Decision (the user, 30 November 2026).** Lieutenant Rose, Fox squad's
commander in the prison (`fox marine 1`), gets a new voice for all 11 of his
lines, and a full set: his four recorded lines that nothing played are placed,
and six openQ4 originals in his voice fill moments that needed one. He is
never placed in the map, so every line plays by radio. The content never says
whether Rose is a man or a woman; the alpha recorded a man (calm lines at
136-181 Hz, a third formant matching the other Fox men's rather than
Vansen's), and the user chose to keep him one. The brief is
[The Awakening's characters](awakening-characters.md#lieutenant-rose).

### The voice

The profile is `voices.rose`. The user designed the voice in the ElevenLabs
app from the description below, unchanged; the account lists it as
`generated` ("(Q4 Awakening) Rose", labelled male, middle-aged, American).

- **Description** (455 characters): "A Marine lieutenant in his early forties,
  pinned down for hours with his squad and running on adrenaline and no
  sleep. Hoarse, tight tenor with a rough edge, pushed high by strain; fast,
  clipped, economical sentences in clean radio procedure. Urgent but never
  panicked: he calls for help, gives orders and shouts over gunfire, and his
  rare thanks come out tired and sincere. Never cocky, never chatty. Clean
  studio recording, no music or background noise."
- **Speech:** `eleven_v3`, stability 0.5 (his lines run from clipped calm to
  shouting over gunfire), similarity 0.8, speed 1.05. Every line carries a
  delivery tag (`[urgent]`, `[clipped]`, `[shouting]`, `[tired, sincere]`...).
  "offa'" is spoken "off of"; captions keep the alpha's words.
- **Kept apart from Markswell,** the other lieutenant on Falcon's radio: a
  hoarse, strained tenor against Markswell's warm, even baritone. The voice
  sits high: the dry test takes measured 225-370 Hz against the alpha's
  153-283 Hz on the same lines. The user heard four test lines against the
  alpha's and approved them.

### How his lines play

All 17 through the `radio` preset, captioned (`subtitle/oq4_vo_fox1_*`) with
no mouth shapes, since he is never seen. The seven the alpha plays keep their
moments. The four it never played, and the six originals (`like` his "Copy
that" for distances and volume), are placed by `oq4_m04_v4::roseRadio`
([M04: Lieutenant Rose's radio](awakening-missions.md#m04-lieutenant-roses-radio--30-november-2026)):
a nag if Falcon is slow to reach his first group, a report and two calls to
hurry on the way to his cell block, a warning, two orders and two shouts for
cover during the extraction, and his answer when Darnell takes one of his men.

### Generating

`speak --takes 3` produced 51 takes (3,255 characters). Each recorded line's
take is the one nearest the alpha's in length: a median 1.08 times the
original, 1.01-1.31; each original line's is the median-length take.

### In the game (30 November 2026)

- **Audio.** 17 Ogg Vorbis takes under `sound/vo_english/awakening/rose/` in
  the English language pack, declared in pak3's `sound/openq4_rose.sndshd`,
  with captions in the language pack's `lipsync/openq4_rose.lipsync`.
- **The swap** is the re-voiced characters' table, ninth row, with its own
  setting, `g_awakeningRoseVoice` (saved, on). With it at 0 his recorded lines
  play the alpha's takes and the originals stay silent.
- **Loaded with the level.** No placed entity's keys name his lines, so the
  campaign repairs load all 17 and their captions when M04 starts; before,
  his seven played lines loaded their captions late.

Probed hidden with no sound device, the setting on and off: every placed line
plays at its moment in order, and at 0 the alpha's takes play and the
originals stay silent (the probes are in
[M04: Lieutenant Rose's radio](awakening-missions.md#m04-lieutenant-roses-radio--30-november-2026)).

**Limits.** The user heard four test lines (his call, "moving in", "we need
cover" and his thanks) against the alpha's and approved the voice; the other
takes have not been listened to.

## Every character's sounds, checked (29 November 2026)

**Request (the user):** confirm each re-voiced character has every sound it
needs; talking to Darnell, for one, played the missing-sample tone. An audit
(`.tmp/voice/audit/sound_audit.py`, untracked) walks every map entity whose
definition names a re-voiced persona, merges its definition chain, the map's
keys and the keys its own map's script sets at run time, and resolves each key
the game itself speaks (talk replies, busy replies, follow, chatter, death and
pain) as the engine does, then checks the declaration and a recording exist.

- **The m01 talk replies (23):** the script sets each talk key to the name of
  another key; the engine read one level and asked for a sound named after a
  key. Fixed: `Awakening_DialogueValue` follows the extra level
  ([register](awakening-missing-voice-lines.md#m01-use-replies-23-resolved-a-key-slip)).
- **Markswell's third busy reply in the prison** was Tak's "Once we get
  Strauss..." in his mouth, so it played in Tak's voice. Fixed: his own unused
  reply, "Dekard, we can't hold this position forever, go!"
  (`awakeningDialogueCorrections`, applied before the re-voice swap).
- **Everything else** the game speaks for Darnell, Tak, Markswell, Mitchell,
  Navajas, Dekard and Strauss resolves to a declared, recorded line, re-voiced
  where it is theirs. Load-time warnings for `dar_tre_reloading` and
  `tak_tre_needocver` are the alpha's declarations of lines it never recorded;
  openQ4's voices have both.
- **Still open:** the two m08 lines the alpha recorded but never declared
  (Navajas's `nava_herightsrg`, Darnell's `darn_dntwrryct`) need their words
  confirmed by ear before the new voices can speak them: the account's key
  cannot use ElevenLabs speech-to-text.

### Markswell's cold-cannon reminder (m03)

**User's idea:** during the cargo fire Markswell presses Dekard a second time,
over the radio, to put it out with the cold cannon. The fire gives 40 seconds
from his first order before the Trianthinide blows and the mission fails, and
the alpha never repeated the order. `oq4_m03::remindCargoFire` waits for that
order, then, while the fire still burns and once the radio is quiet, plays
openQ4's own line at 15 seconds, "Dekard, that fire's still burning! Get on
that cold cannon and put it out, now!" (`vo_marks_dekusecoldcan`, generated in
his voice, `like` his first order for distances and volume), and the alpha's
unused "Dekard, extinguish that cargo NOW!" at 28. The new line exists only in
openQ4's voice: with the alpha's recordings it is undeclared and the radio
stays silent for it. `install` now takes such a line (`like`, its caption, its
mouth shapes from its letters), and the campaign repairs load it with the
level. Probed: lighting the fire plays both reminders in order.

### The gunship's chatter (m03)

**User's choice (30 November 2026)** from the unplayed lines: the gunship
battle's chatter. The alpha recorded it and played little: Tak's clock calls,
Markswell's praise and orders, Darnell's kill calls, the missile nags.
`oq4_m03::gunshipChatter` and its helpers play them on the battle's own state,
all in openQ4's m03 script; the alpha's program is untouched.

- **Tak calls launches.** The campaign repairs give each of the 24 spawners a
  `call` key (the alpha leaves it unset), `oq4_m03::shipLaunching`, which runs
  before the alpha's own `call_spawned`. When the ship really launches (its
  path flag `SPLINE_n_COMPLETED` is set), Tak calls its direction from the
  spawner's HUD compass: "Incoming, 12 o'clock!", "Targets at 2 o'clock!",
  "Flyers at 3 o'clock!", "Inbound, 5 o'clock!", "Flyers on our 6!", "Contact,
  8 o'clock!", "Flyers, 9 o'clock!", "Contact, 10 o'clock!", and "Destroyers at
  2 / 10 o'clock high!" for every bomber; at most every 12 seconds, half the
  time, for fighters.
- **Kills.** The wave counter rises as ships launch and falls only as they die;
  the player's kills raise `TOTAL_PLAYER_KILLS`. About a third of the player's
  kills earn Markswell's praise in turn ("Good shot Dekard!", "Nice shot
  Dekard!", "Dekard, well done!", "Good job Dekard."), at most every 25
  seconds; about a third of the gunners' kills earn Darnell's "I got a lock.
  Strogg down." ("Destroyer down." in the bomber waves) or Markswell's "Nice
  shooting gunners!", at most every 30. A reaction waits up to 6 seconds for a
  quiet radio.
- **Waves.** "Gunners, fire at will!" as the first wave begins; Darnell's
  "Cannons are useless, I'm switching to missiles." in the first bomber wave;
  in a bomber wave with no kill of the player's for 40 seconds, Markswell's
  "Dekard, use your guided missiles!" (Tak's missile question in wave 5), then
  Navajas's jibe 20 seconds later.
- **Restraint.** Every line waits for both radios to be quiet, starts at least
  6 seconds after the last one, and none plays before the battle, during the
  cinematics or during the fires, the ammo jam and the engine restart.
- Darnell's three lines move to the radio preset: they play on the pilot radio,
  as his scripted feedback lines do (re-processed from his takes).

Probed hidden with the player seated in the belly turret by script
(`$player1.enterVehicle( $bottomgun )`): wave 1 plays the fire order, Tak's
launch calls, Darnell's gunner-kill calls and Markswell's gunner praise; a
player kill counted from the console earns his praise; the wave set to 4 from
the console plays the missile switch, "Destroyer down." and both missile nags.
The alpha's own Darnell feedback on a kill and its hull-damage calls do not
check the radio, so now and then one starts over a chatter line.

### Mitchell's combat callouts (m05)

**Request (the user, 29 November 2026):** wire Mitchell's unused m05 barks
into his fighting in bio-processing, so they play in his new voice. Of his 72
re-voiced lines, 18 were recorded, keyed on him and played by nothing. A
baseline probe confirms it: his m05 entity has none of the keys the game
speaks in a fight. His persona drops the retail marine voice set
(`lipsync_marine_act1_3` is commented out), so he made no callouts at all.

- **Callouts, as retail's marines make them.** `awakeningDialogueKeys` gives
  `$redshirt2` (Mitchell until his death scene) the keys the game reads, from
  his own keys, so `Awakening_SwapRevoicedSounds` picks his voice or the
  alpha's by `g_awakeningMitchellVoice`:
  - on first sight of a new enemy, with the player or a squadmate beside him
    (`idAI::AnnounceNewEnemy`, one chance in five, two seconds apart across the
    squad): "To the left." (`lipsync_enemy_left1`), "Coming in from the
    right." (`_right1`), "Check your six." and "They're trying to flank."
    (`_back1`, `_back2`), otherwise "They're coming." (`_default1`);
  - as fight chatter while he has an enemy (`idAI::UpdateChatter`, a line
    about every 25 seconds, give or take a quarter, never over his own
    speech): "Take cover.", "Cover me.", "I'm under heavy fire." and "Get
    down!" (`lipsync_chatter_combat1-4`; `awakeningChatterRates` sets
    `chatter_rate_combat`, which the game needs, only for a speaker given
    chatter and only where the content sets none).
  - `$mitchell_to_die` gets none: he lives only for the Pain Lord's cutscene,
    where a callout would talk over the scene.
- **Two lines at their scenes**, in M05 revision 4
  ([register](awakening-m05-m06.md#m05-revision-4--30-november-2026)):
  "Nothing good happens to humans in this place.", which the writers' list
  puts directly after "What have they done? How can the Strogg do this?" off
  the service lift, and "Check the door." as the storage room's first wave is
  released through a door.
- **Left unplaced, seven earlier drafts of the Strauss scenes:** "There's
  Strauss, we need to try and get him down", "Dekard, try to stop or slow down
  this machine!", "Arrghh... It won't budge", "I can't get him out!", "We need
  to follow him! Let's go Dekard!", "There's Strauss." and "It's got to let
  out somewhere!". The level plays the final takes of the same beats ("There's
  Strauss, we need to get down there!", "Damnit, I can't stop this machine!",
  "This machine has to let out somewhere, we need to follow him", "I should be
  able to open this door so we can follow him"); the drafts would say each
  thing twice.

Validation, hidden Windows x64 OpenGL client with no sound device
(`ALSOFT_DRIVERS=null`, `s_noSound 0`, `s_volume 0`), the setting given on
every launch. Runtime `.tmp/runtime/awakening-m05`: client and packs from
`.install` of 29 November 23:35, candidate game module SHA-256 `226f24df…`.
Logs are in `.tmp/m05-mitchell/`.

| Probe | Result |
| --- | --- |
| `baseline_keys` | The game module before the change: `$redshirt2` has none of the nine keys, and `openq4_testSpeak` reports each one missing. |
| `keys_on` | Each key is restored at spawn (`'redshirt2' speaks 'lipsync_enemy_left1' as 'oq4_vo_mitch_tolft'`) and plays his new take; `chatter_rate_combat` is 25; `$mitchell_to_die` has none of them. |
| `keys_off` | `g_awakeningMitchellVoice 0`: the same nine play the alpha's `vo_mitch_*`, with no missing-sample tone. |
| `storage` | The level's own fight. From the lift through the Viper meeting to the storage room, its first defenders left alive: "They're trying to flank." on first sight of an enemy, "Cover me." 25 s later, "Check the door." as the level released the first wave, then fight chatter 24 to 31 s apart. Mitchell fell to 230 health and recovered. |
| `v4` | Revision 4's two lines play: "Nothing good happens to humans in this place." 2.9 s after "What have they done?", and "Check the door." 1 s into the first wave, with Burleson's "Die Strogg!" 2.1 s later. |

The warnings are the baseline's. **Limits.** Nothing has been listened to.
The new-enemy callouts follow retail's one chance in five, so the live fight
produced one; the keys probe plays the other four. The probe moved the player
by console, not on foot.

### The m01 squad's combat barks

**Request (the user):** wire the squad's unused trench barks into the fighting
in both m01 maps, so they play in the new voices. The trench maps record about
45 short calls each for Darnell and Tak and a few for Navajas that nothing
plays: the generated `m01_stranarus_trench_vo.def` keys them, but no script
speaks those keys, and the classes the squad uses (`m01_darnell`, `m01_tak`,
`m01_navajas`) have no chatter. Retail Quake 4's marines have none either, so
in a fight Tak and Navajas said nothing, and Darnell only spoke retail marine
2's pain and kill lines, which his persona inherits.

**How they play.** `awakeningSquadBarks` (`ContentRepairs.inl`, "The m01
squad's combat barks") gives each class, at spawn and media precache, the
chatter `idAI::UpdateChatter` already speaks: a random line every
`chatter_rate_combat` seconds (14 for Darnell and Tak, 24 for Navajas, who has
two lines), within a quarter of it, while the speaker has an enemy and is not
speaking. Content that gives a class chatter of its own keeps it, and
`g_awakeningContentRepairs 0` leaves the squad as silent as the alpha has it.
The rows name the alpha's lines and run before the re-voice swap, so each
character follows its own voice setting.

- **Darnell, 20 lines:** "Strogg!", "Open Fire!", "Let's go!", "Go! Now!",
  "Take cover!", "Get to cover!", "Move up marines!", "Dekard! You're exposed,
  get to cover!" and others.
- **Tak, 8:** "Open Fire!", "Look out!", "Dekard! Look out!", "Take cover!",
  "Keep moving, we're almost there!", and "I got one!" as his kill
  announcement (`lipsync_victory`, which the game speaks when he kills).
- **Navajas, 2:** "Strogg!" (also his bunker call, already repaired) and
  "Strogg incoming!".
- **The beach turrets:** with a `monster_q4x_beach_turret` as the enemy,
  Darnell and Tak speak the calls written for them
  (`lipsync_chatter_turret`): "The Strogg turrets are on us, get down!",
  "Hold on, we need to stay back until those fire positions are off of us",
  "We need to move while they are reloading!", "They're reloading, go!",
  "Dekard, we need cover!".
- **They wait.** `Awakening_SquadChatter` holds a bark while a squadmate within
  1200 units is speaking or the radio is on the air
  (`idFuncRadioChatter::IsPlaying`), then tries again in two to four seconds,
  so the barks never talk over the story or each other.
- **The two lines only openQ4's voices have,** `vo_dar_tre_reloading` and
  `vo_tak_tre_needocver`, join only while that character's new voice speaks;
  with the alpha's recordings they would sound the missing-sample tone.
- **Saves.** `idAI::Restore` now reads the chatter rates from the spawn
  arguments, as `Spawn` does: they were never saved or reset, so after a load
  they held whatever the freshly allocated object's memory did, for every
  chattering AI, retail's monsters included. A save made before this change
  has no barks on its squad.

**Left out, with why.** The rest of the m01 lines have no scene in the
shipped maps:

- *A cover-to-cover run under the beach turrets:* Darnell's "This channel is
  directly in line with the Strogg turrets", "They'll tear us to shreds unless
  we move while they reload", "Moving", "I'm moving", "Hold on!", "Everybody
  stop!", "Dekard, what are you doing?", "Ok, get ready to move", and Tak's
  "Moving", "I'm moving", "Dekard! Stop!", "Dekards goin for it!", "Right
  behind you Dekard!", "Go Atlas!". The script has the run
  (`m04_trench_unit1_seq_4_team_run_up`), but no trigger calls it.
- *Lifting a fallen harvester's leg:* "Harvester!", "Get Down! Harvester!",
  "We need to move this harvester leg!", "On three...", "Again, on three...",
  the efforts, "Got it! Let's go!", "Dekard, come on, let's go!", "Dekard,
  behind you, keep us covered!", "Dekard, keep us covered while we move this
  walker!", and Tak's "Shit! That walker is blocking our path!", "Damn, it's
  stuck in the ground, lift it up!", "Leg is moved! Let's go!". The maps have
  the wreck only as scenery.
- *A security-door lockout:* Tak's twelve lines from "This security door
  can't be opened from here" to "Ok, opening the door!", with "Not from here.
  This terminal is shot." and "Dekard, you can clear this fire with that
  Strogg cold fire weapon". The shipped building has the freeze-gun fire
  puzzle, which plays its own lines.
- *A door breach and a debris exchange:* Navajas's "It looks like Atlas
  almost breached this door...", "Tak, once the walker is repaired, I'll blow
  the door", "Thats it. Door is ready!", "Blowing the door!", "Dekard, move
  away from the charges!", "Those charges are live, get back!", "Damn. You
  take care of this one too, Tak?", "Then we do it my way...", "Not unless you
  want this entire area to cave in", "I'll stay here and keep Tak covered",
  and Tak's "Navajas, can you clear this debris?". The shipped tunnels have
  him blow the walkers' blockers, with his charge calls over the radio. The
  two charge warnings could play there if the player stands near a charge;
  that needs a script and a distance check, so it is left for a later pass.
- *Earlier takes and finding Razor 16:* lines whose scene plays another take
  (Darnell's "Dekard! Here!" beside "Dekard! Over here!", Tak's "Almost there."
  and "Keep them off me!", the walker-repair alternates "Nah, the weapon and
  guidance systems..." and "Walkers nearly functional, Sir"), and the
  crashed-dropship find ("Lieutenant, we've located the Razor 16 dropship",
  "This must be Razor 16", "It's nearly destroyed", "There it is") that the
  maps have no stop for.
- *Calls with no moment of their own:* Darnell's "The squad is dead ahead",
  "Atlas is moving to flank!", "Yes sir."; Tak's "Dekard!", "Dekard, This
  way!", "Got it.", "Dekard, you're good to go...", "Turret disabled!".

Validation, hidden, no sound device (`ALSOFT_DRIVERS=null`, `s_volume 0`),
`s_showStartSound` and `s_logSpeech`, a game module built from this tree
(`.tmp/runtime/awakening-m01`), kit `.tmp/voice/m01barks` (untracked):

| Probe | Result |
| --- | --- |
| `t1on` | The landing zone fight (trench 1): Tak plays `oq4_vo_tak_kpmov2`, `_openfr1`, `_tkcov2`, `_deklkout1` and Darnell `oq4_vo_darn_tkcov`, `oq4_vo_dar_tre_moveup`, `oq4_vo_darn_keepmov`, about one call every seven seconds, none over another's line. |
| `t1off` | The three voice settings at 0: the same fight plays the alpha's `vo_darn_*` and `vo_tak_*` takes; Darnell has 21 barks and Tak 9, without the two openQ4-only lines. |
| `t2turret` | The last trench (trench 2), Darnell against the beach turrets: `oq4_vo_dar_tre_reloading` and `oq4_vo_darn_strggturrdwn`. |
| `t2nav` | The stairwell fight (trench 2): Navajas plays `oq4_vo_nava_strgg1` and `oq4_vo_nava_strgincom1`, Tak his barks. |
| `t2nav2` / `t2load` | A trench 2 save restored in a fresh process: Navajas's `oq4_vo_nava_strgincom1` and Tak's `oq4_vo_tak_lookout1` against newly spawned Strogg. A save made after a console `script` command does not load (the program lists a file named `console` it cannot recompile), so the save probe uses none. |

**Limits.**

- Nothing has been listened to.
- Darnell's persona gave him retail marine 2's pain, death and kill barks
  (`vo_9_11_*`) beside these; they are his own now (next section).
- Tak's kill line was not seen in a probe: the game announces a kill one time
  in five.
- Vulkan, Linux and macOS were not run.

### Darnell's combat barks

**Decision (the user, 30 November 2026):** Darnell's combat barks speak in his
own voice: his re-voiced takes where the alpha recorded a line that fits, and
new openQ4 lines in his voice for the rest.

**What he had.** His persona, `persona_q4x_darnell_pfc`, inherits retail
marine 2's voice set (`lipsync_marine_act1_2`, 61 lines): pain and death, the
calls on first sight of an enemy (ahead, above, left, right), his kills, the
player's kills, "man down" and friendly fire. In every mission he fought in two
voices. Lieutenant Markswell and Chief Jacobson inherit the same set, so in a
fight Darnell and Markswell also shared one retail voice.

**What he has now,** while `g_awakeningDarnellVoice` is 1 (37 lines in 11
families, `awakeningDarnellBarks` in `ContentRepairs.inl`):

| Family | When the game speaks it | His lines |
| --- | --- | --- |
| pain | hit (animation frames) | "Urrggh!", "Ugh!" (his m02 takes), "Hngh!", "Agh! Damn it!" |
| death | killed | "Aaarrgh!", "Ugh... damn...", "Nnnaargh!" (his recorded death cry is a radio take) |
| enemy_default | first sight of a new enemy, a squadmate near | "Strogg!" (m01, m02), "Incoming!", "Open fire!" (m04), "Contact! Light 'em up!", "Come on! Who wants some?!" |
| enemy_high | the enemy is well above him | "Above us!" (m04), "Up top! They're up high!" |
| enemy_left, enemy_right | the enemy is to the player's side | "Contact left!", "On your left, Dekard!"; "Right side! Right side!", "They're comin' in on the right!" |
| enemy_back | the enemy is behind the squadmate nearest it | "Behind us!", "Dekard, check your six!" |
| mandown | a squadmate dies near him | "Man down! Damn it!", "They got one of ours!", "We lost a marine! Keep firin'!" |
| victory | he kills an enemy | "Ha! Got one!", "That's what I'm talkin' about!", "Scratch one Strogg!", "Who's next?!", "Down you go." |
| niceshot | the player kills an enemy near him | "Darnell and Dekard, raising hell once again!", "The Squibs don't stand a chance!" (m02), "Just like the good old days eh Deckard?" (m04), "Nice shot, Sarge!", "Hell yeah, Dekard! Keep 'em comin'!" |
| checkfire | the player shoots him | "Dekard, what are you doing?" (m01), "Whoa! Watch your fire!", "Hey! I'm on your side, Dekard!" |

The 26 new lines are the Darnell group's last 26 entries (see the table
below), generated in his voice three takes each (2442 characters), the
median-length take picked and one near-silent take passed over; each is
`like` his m01 "Strogg!" for distances and volume, captioned, with mouth shapes
from its letters. The 11 recorded ones are his existing dry takes.

**How it plays.** `idEntity::Spawn` copies a persona's keys over the entity's
own, so no map or class key could replace them; `Awakening_PersonaArgs` hands
that copy an edited persona instead. A family is his own only when every line
in it speaks in his new voice, so `g_awakeningDarnellVoice 0` leaves him
retail's set, as the alpha has it. Retail's `enemy_behind` keys give way to
`enemy_back`, the name the game reads (`idAI::AnnounceNewEnemy`). His lines load
with every level an entity wears his persona in, since the level's media pass
never sees persona keys. A save keeps the keys its level started with.

**His busy replies.** The same copy put retail's "Move along. I'm busy."
(`vo_9_11_30_2`) over his own first reply when he is busy in m02 ("Darnell and
Dekard, raising hell once again!") and m04 ("I should've brought my shotgun for
this shit."). A speaker whose own keys have busy replies now keeps them, while
the content repairs are on; it does not depend on the voice.

Validation, hidden, no sound device (`ALSOFT_DRIVERS=null`, `s_volume 0`),
kit `.tmp/voice/m01barks` (untracked):

| Probe | Result |
| --- | --- |
| `dm04on` | In the prison, `openq4_testSpeak darnell` with one key of each family plays his own take (`oq4_vo_darn_pain3`, `_die2`, `_contact`, `_uptop`, `_contleft`, `_onright`, `_checksix`, `_mandown`, `_scratchone`, `_niceshotsarge`, `oq4_vo_dar_tre_whatdoing`, `oq4_vo_darn_onyourside`); `lipsync_enemy_behind1` and `lipsync_victory8` are gone; busy replies 1 and 2 play `oq4_vo_darn_ishldbrt` and `_justlikeold`. |
| `dm04off` | `g_awakeningDarnellVoice 0`: every family plays retail's `vo_9_11_*`; busy replies 1 and 2 play the alpha's `vo_darn_ishldbrt` and `vo_darn_justlikeold`. |
| `dm04main` | `main` before this change: his first busy reply plays retail's `vo_9_11_30_2`. |
| `dt1on` | The trench 1 landing fight: his pain is `oq4_vo_darn_pain2` and `_pain3`, beside his m01 barks; no late-load warning. |

**Limits.** Nothing has been listened to. Jacobson keeps retail marine 2's
set; Markswell's own barks followed (next section). Vulkan, Linux and macOS
were not run.

### Markswell's combat barks

**Decision (the user, 30 November 2026):** Lieutenant Markswell's combat barks
speak in his own voice, as Darnell's do: his re-voiced takes where the alpha
recorded a line that fits, and new openQ4 lines in his voice for the rest,
written for an officer: measured and in command, not Darnell's swagger.

**What he had.** His persona, `persona_q4x_markswell_lt`, inherits the same
retail marine 2 set as Darnell's (`lipsync_marine_act1_2`), so in a fight he
spoke in retail's actor beside his new voice, and until Darnell's change the two
of them shared that one voice. He fights beside the player in m01 (both trench
maps), m02 and the m04 prison; his m06 entities are passive and do not fight.
Of his 84 dry takes only two fit a combat call: "Take that thing out!" (m02) and
"Good job Dekard!" (m01). The rest are briefings, orders and nags.

**What he has now,** while `g_awakeningMarkswellVoice` is 1 (27 lines in 11
families, his rows of `awakeningPersonaBarks` in `ContentRepairs.inl`):

| Family | When the game speaks it | His lines |
| --- | --- | --- |
| pain | hit (animation frames) | "Ngh!", "Agh! I'm hit.", "Ugh! Keep firing!" |
| death | killed | "Aaagh!", "Ugh... carry on...", "Nnngh!" |
| enemy_default | first sight of a new enemy, a squadmate near | "Take that thing out!" (m02), "Contact! Weapons free!", "Hostiles ahead! Engage!" |
| enemy_high | the enemy is well above him | "Above us! High ground!", "Hostiles up high!" |
| enemy_left, enemy_right | the enemy is to the player's side | "Contact, left flank!", "Dekard, your left!"; "Right flank! Right flank!", "Dekard, on your right!" |
| enemy_back | the enemy is behind the squadmate nearest it | "Rear contact! Behind us!", "Watch your six, marine!" |
| mandown | a squadmate dies near him | "Man down! Hold the line!", "We lost one. Make it count." |
| victory | he kills an enemy | "Hostile down.", "Target neutralized.", "That's one less." |
| niceshot | the player kills an enemy near him | "Good job Dekard!" (m01), "Fine shooting, Sergeant!", "Nice work, Dekard." |
| checkfire | the player shoots him | "Check your fire, marine!", "Hold your fire! Friendly!" |

The 25 new lines are the Markswell group's last 25 entries (see the table
below), generated in his voice (stability 1.0) three takes each (2241
characters). Each line's take is the median by speaking length among the takes
with no clipped samples; no take was silent, and only "Hostiles ahead! Engage!"
had all three touching full scale (its pick, two samples). The installed takes
run 1.0-2.4 s. Each is `like` his m01 "Good job Dekard!" for distances and
volume, captioned, with mouth shapes from its letters.

**How it plays.** Darnell's table became one per-persona table: each row names
the persona whose retail set it replaces, and `Awakening_PersonaArgs` and the
precache read only that persona's rows, so Markswell joined with rows and
Darnell's behaviour is unchanged. Everything else is as for Darnell: a family
is his own only when every line in it speaks in his new voice, so
`g_awakeningMarkswellVoice 0` leaves him retail's set; `enemy_behind` gives way
to `enemy_back`; his lines load with every level an entity wears his persona
in; a save keeps the keys its level started with.

**His busy replies.** The persona's retail "Move along. I'm busy."
(`vo_9_11_30_2`) overwrote his own first reply when he is busy in m02 ("I'd
sure like to know how the EMP convoys are proceeding.") and m04 ("Get moving
Dekard, now!"). Like Darnell's, they are his own again while the content
repairs are on, whatever the voice.

**`cin_mcc2_sledge`.** m06's cinematic stand-in for Sledge carries Markswell's
persona by a content slip, so it wears his head and name. It only loops an idle
animation in the intro and is removed afterwards: it never fights or speaks, so
his barks on it change nothing, and m06 loads his lines anyway for his real
entity there. The slip is left as the alpha has it.

Validation, hidden, no sound device (`ALSOFT_DRIVERS=null`, `s_volume 0`),
runtime `.tmp/runtime/awakening-markswell`, kit `.tmp/markswell-barks`
(untracked):

| Probe | Result |
| --- | --- |
| `mb_m04on` | In the prison, `openq4_testSpeak markswell` with one key of each family plays his own take (`oq4_vo_marks_pain1`, `_pain3`, `_die1`, `_die3`, `_takeout2`, `_hostahead`, `_uphigh`, `_leftflank`, `_yourright`, `_rearcontact`, `_watchsix`, `_lostone`, `_oneless`, `_goodjobdek`, `_nicework`, `_checkfire`, `_holdfire`); `lipsync_enemy_behind1` and `lipsync_victory8` are gone; busy replies 1 to 3 play `oq4_vo_marks_getnow`, `_areyouhard` and `_holdposition`. Darnell's families are unchanged (11 in his own voice). |
| `mb_m04off` | `g_awakeningMarkswellVoice 0`: every family plays retail's `vo_9_11_*`; busy replies 1 to 3 play the alpha's `vo_marks_getnow`, `vo_marks_areyouhard` and `vo_marks_holdposition`. |
| `mb_m04main` | `main` before this change (`.install`): his first busy reply plays retail's `vo_9_11_30_2`. |
| `mb_m02on` | The Trianthinide facility logs `'markswell' keeps his own busy replies and 11 combat families in his own voice` at load. Its spoken probe could not run: hidden m02 runs hit a renderer fault as the cfg starts, on `main`'s build as well (`mb_m02main`). |

**Limits.** Nothing has been listened to. Chief Jacobson keeps retail marine
2's set (he has no openQ4 voice). The busy-reply fix needs the content repairs.
Vulkan, Linux and macOS were not run.

## The Awakening in English (29 November 2026)

**Decision (the user, 29 November 2026):** openQ4's voices follow retail
Quake 4's packaging, as "The Awakening in English" pack,
`zpak_english_awakening.pk4`. The sections above record where each voice went
on the day; since this decision the layout is retail's:

- **Declarations** stay in pak3 (`sound/openq4_<character>.sndshd`) and name
  `sound/vo/awakening/<character>/<line>.ogg`. A sound/vo/ sample also gets
  `SSF_VO`, as retail's voice does, which the earlier `sound/vo_openq4/` paths
  missed.
- **Takes** are in the language pack under `sound/vo_english/awakening/<character>/`,
  found from the player's language, then English, so a French or Russian
  player hears the English takes until a pack for that language exists.
- **Lip sync** (`lipsync/openq4_<character>.lipsync`: English captions and
  mouth shapes) is in the language pack too.
- `elevenlabs_voice.py install` writes this layout (`pack_path`); re-running it
  for all eight voices after the move changed no file.
  `voice_generation_lines.py` checks it and the pack table.

## Retail Quake 4's radio

**Request (the user, 29 November 2026).** Many of The Awakening's radio voices
lack a radio effect; openQ4's must closely match legacy Quake 4's. The alpha's
radio lines are mostly dry studio takes (Tak's 76: median low end -7 dB below
250 Hz, the same as his face-to-face lines), and `func_radiochatter` plays a
sound as it is, so nothing in the engine adds the effect.

### Measured from retail

Retail ships 643 squad lines twice: dry, and as a `helmet/` copy that its
`<shader>_h` declarations play over the helmet radio (`zpak_english.pk4`). 60
pairs, measured against each other:

- **The band.** The copy keeps 0.8-2.2 kHz, peaking at 1.0-1.3 kHz with a
  second peak near 2 kHz and a dip at 1.6 kHz; it is about 25 dB down at
  400-600 Hz, 37-42 dB down under 250 Hz and 25-30 dB down at 3-6 kHz.
- **The drive.** Speech's crest factor falls from 13.9 to 11.8 dB; the copy
  speaks about 2 dB hotter (active level -10.4 against -12.7 dBFS) and its
  peaks clip.
- **The keys.** 41 of 60 copies open with the same 80 ms key-up and 55 close
  with the same key-down: two clicks ringing at 1.1 and 1.9 kHz over a faint,
  band-limited hiss, then the gate shuts. The key-down follows the last word
  by about 50 ms. Retail has no separate sound for them; each copy carries its
  own.
- **No hiss under speech.** The copies' noise floor (-45.7 dB) is the dry
  lines' (-47.2 dB).

### The `radio` preset

`elevenlabs_voice.py`'s `radio` preset rebuilds that chain on openQ4's own
audio; none of retail's audio is copied. The measured curve becomes a
minimum-phase filter (the set rings after a click, never before), then a
`tanh` drive (1.8), then a correction fitted by processing retail's own dry
lines and matching their helmet copies band by band: the drive's harmonics and
the curve's noisy low end, which a transfer measurement cannot see. The keys
are synthesised (fixed seeds, so every line keys alike, as retail's do) from
clicks and hiss through the same chain, timed and levelled to retail's 10 ms
envelopes. A lookahead limiter, not a waveshaper, holds the peaks under
-0.5 dBFS, so it adds no harmonics of its own.

Retail's dry lines through the preset, against retail's helmet copies of the
same lines:

| Measure | openQ4 | Retail |
| --- | --- | --- |
| Band levels, 300 Hz-6 kHz (1/3 octave) | median 0.3 dB, worst 0.8 dB from retail | |
| Crest factor (speech) | 11.9 dB | 11.6 dB |
| Active level | -11.0 dBFS | -10.4 dBFS (its peaks clip) |
| Key-up, 10 ms frames (dB) | -20 -11 -17 -14 -13 -26 -29 -25 | -22 -10 -19 -17 -15 -31 -29 -27 |
| Key-down, 10 ms frames (dB) | -47 -45 -45 -44 -38 -12 -19 -22 -24 -30 -10 | -45 -47 -52 -54 -39 -12 -17 -26 -31 -30 -13 |

A line whose script breaks up into static (two of Tak's m02 lines) carries
`static` points: the span from a word's start becomes crackle before the
radio colours it. A line both spoken face to face and played by radio installs
dry with a radio copy, `oq4_<name>_radio`, which the radio plays
(`Awakening_RevoicedRadio`).

Darnell's 35 radio lines, installed dry or through a rough helmet filter on
28 November, now go through the preset too (re-processed from the same
takes; no new generation). The alpha's actors' radio lines are still dry:
their recordings are the alpha's, and openQ4 ships none of them.

## The multiplayer announcer

**Decision (the user, 30 November 2026).** openQ4 gets its own announcer: an
original voice from ElevenLabs Voice Design that records the whole set, so a
match never mixes two voices. Quake 4's announcer stays available.

**The voice.** The user designed it in the ElevenLabs app from the `announcer`
profile's description (`category generated`; the id is kept in
`.tmp/voice/announcer/voice.json`, never in the repository). The description
asks for a larger-than-life arena announcer: a deep bass-baritone, slow and
deliberate, cold with dry amusement, with flat countdowns and controlled
bellowed calls, and no game terms. The stock announcer measures a median
pitch of about 88 Hz; the new voice sits around 76 Hz on the same measure,
in the same register without imitating the stock actor.

**The lines.** 213 clips, 2,847 characters: the 70 stock calls re-voiced,
the planned events, the optional calls, mode names and award names, 29 more
events from a second audit of the game code on 30 November (DeadZone
control, One Flag CTF's neutral flag, limits, telefrags, coin tosses,
timeouts by side, series results, Duel queue calls and more), and 21 lines
for Horde. Round and wave numbers are not combined clips (the user's call):
"Round" and "Wave" are clips of their own, and twenty spoken numbers, one to
twenty, follow either; the game plays the word and the number back to back.
The first recording's forty combined clips ("Round one", "Wave one" ...)
were replaced the same day. The stock
lines' words are openQ4's own; the decision named each stock line's event,
and the new voice does not have to say what the stock actor said.

**Recording.** `eleven_v3` at stability 1.0, so every call sounds the same;
17 bellowed calls ("Fight!", "Humiliation", "Rampage", "Overtime!") loosen to
0.5. Three takes a line (9,510 characters, and 135 more for the words and
numbers). A re-voiced stock line keeps the
take nearest the stock clip's speech length, since the event's timing was
built around it; any other line keeps its middle-length take. Nothing was
listened to before install.

**Processing and install.** The `announcer` preset cuts the rumble and levels
the speech to the stock announcer's hot mastering, dry: the clip plays as a
global sound. `install` writes `content/baseoq4/pak0/sound/
openq4_announcer.sndshd` (one `oq4_<name>` declaration per line, carrying
the stock declarations' distances and volume) and the takes as 44.1 kHz mono
Ogg Vorbis under pak0's `sound/vo_english/mp_openq4/` (6.4 MB), found from
`sound/vo/mp_openq4/` by the player's language, then English. pak0 is the core
pack, which every client loads.

**The game.** `g_announcer` (archived; 1 openQ4's, the default; 0 Quake 4's)
is a choice on Player Setup's HUD tab. `announcerSoundInfo[]` in
`MultiplayerGame.cpp` gives every cue its stock sound, its openQ4 line and,
for an event Quake 4 never voiced, the stock cue it falls back on; a
`static_assert` holds it to one entry per cue. With Quake 4's announcer chosen
every cue plays what it played before, and the new events stay silent. The
award voices, which the player definition names, follow the same choice.
There are 173 cues, under the 256 a byte on the wire allows. "Round" and
"Wave" lead into a number cue, so they are never cut short by the next cue,
as a sent cue otherwise may be.

**Wired** (server-decided cues travel by `AnnounceTo`):

| Event | Before | Now |
| --- | --- | --- |
| Round countdown | "Prepare to fight" | "Round" and its number (to twenty); match point or final round when it can end the match |
| Round result | "You score", "Enemy scores", "Teams are tied" | round won, lost or drawn; spectators hear which team won |
| Last one standing | "One frag left" | its own line; the other side hears one enemy remaining |
| Timed overtime | text only | overtime, second overtime, third overtime |
| Team match result | a tie told the Strogg they won; spectators heard a stale team's result | match drawn; spectators hear which team won |
| Forfeit, mercy rule, abort | text only | voiced |
| Timeouts, pauses, resumption, disconnect pause | text only, and nothing in managed matches | voiced, by side for a team timeout |
| CTF for spectators | silent | which team has, dropped or got back a flag, and which scored |
| One Flag CTF's neutral flag | silent | taken (from each side), dropped, returned, scored |
| DeadZone control | the zone's colour | your team or the enemy controls it, contested, neutral; spectators hear the team |
| Freeze Tag | text only | frozen, thawed, team mate frozen or thawed |
| Quad Hog | "Quad Damage" | you are the Quad Hog; Quad Damage is loose |
| Guard, Scout, Doubler, Ammo Regeneration, Adrenaline | silent | named |
| FC armour regeneration | "Regeneration" | armour regeneration |
| The last half minute | silent | thirty seconds, ten seconds |
| Time, frag and capture limits; telefrags | chat only | voiced |
| Coin toss, team shuffle | chat only | heads or tails; teams shuffled |

**Horde** (wired after Horde landed, at its session's request): "Wave" and
the wave's number at the countdown, or the final wave of a finite run; the
wave's kind as it goes live (boss wave, swarm, closing in, heavy assault, a
champion); the boss's name as it deploys and its defeat; wave cleared;
flawless wave, back in the fight, last life and out until the next wave to
the player concerned; and at the end, Victory or Defeat to everyone. Horde's
match end used to tell the top scorer "You win" and the rest "You lose"
whether the run was won or lost; with Quake 4's announcer it now says "You
win" or "You lose" to everyone by the run's result.

**Recorded, not wired yet.** The mode and award names (nothing plays an
intro or an awards reel), warmup, waiting for players, one capture
remaining, vote for the next map, series results, the Duel queue calls, a
Tourney bye, a round's time running out, team regeneration (not told apart
from the personal power-up when it arrives) and Red Rover's side switch
(which already hears "You are on the ...").

**Verified.** A hidden Clan Arena listen server with three bots, once with
each announcer, logging every cue (`developer 1` prints `announcer: cue N
plays <sound>`): openQ4's said "Round" then "one" (and "two") ahead of the
countdown, match point, round lost and last one standing; Quake 4's played prepare to fight, enemy scores
and one frag left for the same events, as before. An eliminated Clan Arena
player follows the round as a spectator but keeps its side, and now hears
its own result. A hidden three-wave Horde run with two bots (waves forced
clear with `hordeKillAll`) said "Wave" then "one", "Wave" then "two", "Final
wave", "Wave cleared" after each and "Victory!" at the end; bosses, wave
kinds and lives did not come up in three waves. Open: a person listening to every line in play.

## Decisions before generating

1. **The announcer's voice** (decided 30 November: a new openQ4 announcer;
   see [The multiplayer announcer](#the-multiplayer-announcer)). Every new multiplayer line has to sound like the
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

#### Multiplayer announcer: missing events (52 clips, 589 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `round` | announcer | Round | said before a number clip: round n is 'Round' then the number (to twenty) |
| `number_1` | announcer | One | a number called after 'Round' or 'Wave' |
| `number_2` | announcer | Two |  |
| `number_3` | announcer | Three |  |
| `number_4` | announcer | Four |  |
| `number_5` | announcer | Five |  |
| `number_6` | announcer | Six |  |
| `number_7` | announcer | Seven |  |
| `number_8` | announcer | Eight |  |
| `number_9` | announcer | Nine |  |
| `number_10` | announcer | Ten |  |
| `number_11` | announcer | Eleven |  |
| `number_12` | announcer | Twelve |  |
| `number_13` | announcer | Thirteen |  |
| `number_14` | announcer | Fourteen |  |
| `number_15` | announcer | Fifteen |  |
| `number_16` | announcer | Sixteen |  |
| `number_17` | announcer | Seventeen |  |
| `number_18` | announcer | Eighteen |  |
| `number_19` | announcer | Nineteen |  |
| `number_20` | announcer | Twenty |  |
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
| `stock_three` | announcer | Three | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_two` | announcer | Two | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_one` | announcer | One | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_you_win` | announcer | You win | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_you_lose` | announcer | You lose | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_fight` | announcer | Fight! | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_sudden_death` | announcer | Sudden death | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_vote_failed` | announcer | Vote failed | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_vote_now` | announcer | Vote now | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_vote_passed` | announcer | Vote passed | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_one_frag` | announcer | One frag left | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_two_frags` | announcer | Two frags left | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_three_frags` | announcer | Three frags left | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_one_minute` | announcer | One minute remaining | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_five_minute` | announcer | Five minutes remaining | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_prepare_to_fight` | announcer | Prepare to fight | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_quad_damage` | announcer | Quad Damage | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_regeneration` | announcer | Regeneration | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_haste` | announcer | Haste | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_invisibility` | announcer | Invisibility | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tied_lead` | announcer | You are tied for the lead | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_taken_lead` | announcer | You have taken the lead | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_lost_lead` | announcer | You have lost the lead | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_enemy_score` | announcer | The enemy scores | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_you_score` | announcer | You score | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_teams_tied` | announcer | Teams are tied | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_strogg_lead` | announcer | Strogg lead | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_marines_lead` | announcer | Marines lead | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_join_marine` | announcer | You are on the Marines | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_join_strogg` | announcer | You are on the Strogg | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_ctf_you_have_flag` | announcer | You have the flag | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_ctf_team_has_flag` | announcer | Your team has the flag | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_ctf_enemy_has_flag` | announcer | The enemy has your flag | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_ctf_team_drops` | announcer | Your team dropped the flag | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_ctf_enemy_drops` | announcer | The enemy dropped your flag | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_ctf_flag_returned` | announcer | Your flag was returned | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_ctf_enemy_returns` | announcer | The enemy flag was returned | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_award_capture` | announcer | Capture | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_award_humiliation` | announcer | Humiliation | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_award_impressive` | announcer | Impressive | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_award_excellent` | announcer | Excellent | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_award_assist` | announcer | Assist | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_award_defense` | announcer | Defense | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_award_combo_kill` | announcer | Combo kill | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_award_rampage` | announcer | Rampage | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_award_holy_shit` | announcer | Holy shit! | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_advance` | announcer | You advance | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_start` | announcer | The tournament begins | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_done` | announcer | The tournament is over | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_eliminated` | announcer | You have been eliminated | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_won` | announcer | You won the tournament | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_prelims` | announcer | Preliminaries | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_quarter_finals` | announcer | Quarter finals | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_semi_finals` | announcer | Semi finals | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_final_match` | announcer | Final match | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_waiting` | announcer | Waiting for an arena | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_team_ammo_regen` | announcer | Team ammo regeneration | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_team_doubler` | announcer | Team doubler | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_guard` | announcer | Guard | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_scout` | announcer | Scout | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_doubler` | announcer | Doubler | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_ammo_regen` | announcer | Ammo regeneration | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_arena_1` | announcer | Join arena one | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_arena_2` | announcer | Join arena two | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_arena_3` | announcer | Join arena three | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_arena_4` | announcer | Join arena four | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_arena_5` | announcer | Join arena five | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_arena_6` | announcer | Join arena six | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_arena_7` | announcer | Join arena seven | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |
| `stock_tourney_arena_8` | announcer | Join arena eight | re-voiced: plays in place of retail's line while the openQ4 announcer is chosen |

#### Multiplayer announcer: events found 30 November (29 clips, 550 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `warmup` | announcer | Warmup | warmup banner, text only (mp/GameState.cpp) |
| `waiting_for_players` | announcer | Waiting for players | not enough players to start; HUD text only |
| `timelimit` | announcer | Time limit reached | MSG_TIMELIMIT, chat only |
| `fraglimit` | announcer | Frag limit reached | MSG_FRAGLIMIT, chat only |
| `capturelimit` | announcer | Capture limit reached | MSG_CAPTURELIMIT, chat only |
| `times_up` | announcer | Time's up | a round's timer runs out (mp/RoundGameState.cpp); silent |
| `telefrag` | announcer | Telefrag! | MSG_TELEFRAGGED, chat only |
| `coin_heads` | announcer | Heads | coin-toss vote, chat only |
| `coin_tails` | announcer | Tails | coin-toss vote, chat only |
| `teams_shuffled` | announcer | Teams shuffled | shuffle vote passes; silent |
| `timeout_marines` | announcer | Marines call a timeout | a side's timeout; the generic 'Timeout' covers others |
| `timeout_strogg` | announcer | Strogg call a timeout |  |
| `series_marines_win` | announcer | Marines win the series | best-of series end; Match Control card only |
| `series_strogg_win` | announcer | Strogg win the series |  |
| `oneflag_dropped` | announcer | The flag has been dropped | One Flag CTF neutral flag; HUD only, silent |
| `oneflag_returned` | announcer | The flag has been returned | One Flag CTF neutral flag back at the centre; silent |
| `dz_team_controls` | announcer | Your team controls the Dead Zone | zone taken or regained; zone colour only |
| `dz_enemy_controls` | announcer | The enemy controls the Dead Zone |  |
| `dz_contested` | announcer | The Dead Zone is contested | zone deadlocked |
| `dz_neutral` | announcer | The Dead Zone is neutral | zone goes neutral |
| `dz_get_to_zone` | announcer | Get to the Dead Zone! | DeadZone power-up picked up; text only |
| `dz_marines_control` | announcer | Marines control the Dead Zone | spectators and casters |
| `dz_strogg_control` | announcer | Strogg control the Dead Zone | spectators and casters |
| `teammate_thawed` | announcer | Teammate thawed | Freeze Tag, text only (mp/RoundModes.cpp) |
| `switched_sides` | announcer | You've switched sides | Red Rover conversion on death |
| `new_challenger` | announcer | A new challenger | Duel: the next player is seated |
| `up_next` | announcer | You're up next | Duel queue |
| `tourney_bye` | announcer | You have a bye | Tourney bye, text only |
| `team_regeneration` | announcer | Team regeneration | bought team health regeneration plays plain 'Regeneration' today |

#### Multiplayer announcer: Horde (in development) (21 clips, 270 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `wave` | announcer | Wave | said before a number clip: wave n is 'Wave' then the number (to twenty) |
| `horde_final_wave` | announcer | Final wave | the last wave, and past twenty |
| `horde_wave_cleared` | announcer | Wave cleared | voiced 'You score' (the round alias) today |
| `horde_defeat` | announcer | Defeat | every fighter down; voiced 'Enemy scores' today |
| `horde_victory` | announcer | Victory! | every wave survived; text only |
| `horde_boss_wave` | announcer | Boss wave! | text only |
| `horde_boss_defeated` | announcer | Boss defeated | text only |
| `horde_boss_gladiator` | announcer | Gladiator | boss arrives (mp/HordeDirector.h) |
| `horde_boss_heavy_hover_tank` | announcer | Heavy Hover Tank |  |
| `horde_boss_network_guardian` | announcer | Network Guardian |  |
| `horde_boss_makron` | announcer | Makron |  |
| `horde_boss_valkaryne` | announcer | Valkaryne |  |
| `horde_boss_pain_lord` | announcer | Pain Lord |  |
| `horde_champion` | announcer | A champion approaches | champion wave |
| `horde_swarm` | announcer | The swarm approaches | themed wave |
| `horde_closing_in` | announcer | They're closing in | themed wave |
| `horde_heavy_assault` | announcer | Heavy assault | themed wave |
| `horde_flawless` | announcer | Flawless wave! | a wave with no deaths |
| `horde_back_in_fight` | announcer | Back in the fight | a fallen fighter rallies |
| `horde_last_life` | announcer | Last life | lives warning |
| `horde_out_until_next` | announcer | You're out until the next wave | eliminated for the wave |

#### Multiplayer announcer: countdowns, Horde fight and gaps (31 clips, 408 characters)

Generated 2 December 2026 on the same openQ4 announcer voice (`eleven_v3`, stability `1.0` for steady calls and `0.5` for bellowed calls), alongside refreshing `stock_award_rampage` to bellowed `Rampage!`. The eight `horde_fight_*` lines share the multi-sample `no_dups` shader `oq4_announce_horde_fight`.

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `match_begins_in` | announcer | Match begins in | match countdown lead-in before 3-2-1 |
| `round_begins_in` | announcer | Round begins in | round countdown lead-in before 3-2-1 |
| `wave_begins_in` | announcer | Wave begins in | Horde wave countdown lead-in before 3-2-1 |
| `begins_in` | announcer | Begins in | short countdown lead-in after Round N / Wave N |
| `play_resumes_in` | announcer | Play resumes in | pause/timeout resume countdown lead-in |
| `prepare_your_team` | announcer | Prepare your team | team-mode match countdown callout |
| `horde_fight_incoming` | announcer | Incoming! | Q2REX/MMREX Horde wave-start (`oq4_announce_horde_fight`, `no_dups`) |
| `horde_fight_lock_and_load` | announcer | Lock and load! | Q2REX/MMREX Horde wave-start (`oq4_announce_horde_fight`, `no_dups`) |
| `horde_fight_here_they_come` | announcer | Here they come! | Horde wave-start (`oq4_announce_horde_fight`, `no_dups`) |
| `horde_fight_hold_the_line` | announcer | Hold the line! | Horde wave-start (`oq4_announce_horde_fight`, `no_dups`) |
| `horde_fight_weapons_free` | announcer | Weapons free! | Horde wave-start (`oq4_announce_horde_fight`, `no_dups`) |
| `horde_fight_stand_your_ground` | announcer | Stand your ground! | Horde wave-start (`oq4_announce_horde_fight`, `no_dups`) |
| `horde_fight_survive` | announcer | Survive! | Horde wave-start (`oq4_announce_horde_fight`, `no_dups`) |
| `horde_fight_give_them_hell` | announcer | Give them hell! | Horde wave-start (`oq4_announce_horde_fight`, `no_dups`) |
| `horde_wildcard_clone_army` | announcer | Clone Army! | Horde wildcard wave |
| `horde_wildcard_glass_cannon` | announcer | Glass Cannon! | Horde wildcard wave |
| `horde_wildcard_low_gravity` | announcer | Low Gravity! | Horde wildcard wave |
| `horde_wildcard_pinball_night` | announcer | Pinball Night! | Horde wildcard wave |
| `horde_wildcard_gauntlet_storm` | announcer | Gauntlet Storm! | Horde wildcard wave |
| `horde_wildcard_get_over_here` | announcer | Get over here! | Horde wildcard wave |
| `horde_extra_life` | announcer | Extra life! | Horde boss-kill extra-life reward |
| `horde_momentum` | announcer | Momentum | Horde killstreak momentum lead-in before `number_1..20` |
| `horde_teammate_rallied` | announcer | Teammate back in the fight | Horde squad rally notice |
| `first_frag` | announcer | First frag! | first PvP frag of a live match |
| `overtime_respawn` | announcer | Respawn delay increased | prolonged overtime respawn delay step-up |
| `round_over` | announcer | Round over | neutral round-end fallback cue |
| `name_horde` | announcer | Horde | gametype name |
| `name_overload` | announcer | Overload | gametype name |
| `name_harvester` | announcer | Harvester | gametype name |
| `name_domination` | announcer | Domination | gametype name |
| `name_attack_defend` | announcer | Attack and Defend | gametype name |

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

#### Awakening Darnell re-voiced (191 clips, 7975 characters)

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
| `vo_darn_ltmitchwnd` | darnell | Lieutenant, Mitchell has stabilized the wounded, we are pushing into the facility | radio; m02_trian; plays by radio; original 4.24 s |
| `vo_darn_yessir` | darnell | Yes sir. | radio; m02_trian; plays by radio; original 0.86 s |
| `vo_darn_mitchlocterm` | darnell | Darnell here, Mitchell and I have located a terminal that Tak needs to ID for data mining, could be paydirt. | radio; m02_trian; plays by radio; original 5.9 s |
| `vo_darn_copylttell` | darnell | Copy Lieutenant, tell that pair to double time it, we've got some company down here. | radio; m02_trian; plays by radio; original 3.89 s |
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
| `vo_darn_takmeetmarks` | darnell | Tak, Dekard, we're meeting back up with Markswell and Navajas, you should keep moving | radio; m02_trian; plays by radio; original 4.06 s |
| `vo_darn_itnotthatbg` | darnell | It's not that big, the REAL big ones take more than just Dekard here to take down! | human; m02_trian; original 3.84 s |
| `vo_darn_alrightvans` | darnell | Allright! Vansen's back, this time with some heavier air support firepower! | human; m02_trian; original 4.1 s |
| `vo_darn_townsatk` | darnell | Townsend and Atkins weren't so lucky. | human; m03_airassault; original 1.96 s |
| `vo_darn_goodhobtakdek` | darnell | [shouting] Good job Tak and Dekard! | human; m03_airassault; original 1.44 s |
| `vo_darn_whathellwar` | darnell | What the hell, this war just took ten steps in the wrong direction. | human; m03_airassault; original 3.61 s |
| `vo_darnell_wetwomen` | darnell | [shouting] We're two men short! | human; m03_airassault; original 1.29 s |
| `vo_darn_topsideturr` | darnell | Topside turret good to go. | radio; m03_airassault; plays by radio; original 1.84 s |
| `vo_darn_gotalock` | darnell | I got a lock. Strogg down. | human; m03_airassault; original 1.75 s |
| `vo_darn_watchtarg` | darnell | Watch out, Dekard, target headed your way. | radio; m03_airassault; plays by radio; original 2.31 s |
| `vo_darn_flydown` | darnell | Flyer down. | radio; m03_airassault; plays by radio; original 1.06 s |
| `vo_darn_destdown` | darnell | Destroyer down. | human; m03_airassault; original 1.25 s |
| `vo_darn_threemore` | darnell | Three more down. | radio; m03_airassault; plays by radio; original 1.2 s |
| `vo_darn_cannonsuseless` | darnell | Cannons are useless, I'm switching to missiles. | human; m03_airassault; original 2.3 s |
| `vo_darn_illkeepcov` | darnell | I'll keep us covered, go Dekard. | radio; m03_airassault; plays by radio; original 1.77 s |
| `vo_darn_rogerthtlt` | darnell | Roger that lieutenant. | human; m03_airassault; original 1.23 s |
| `vo_darn_shitgunsdead` | darnell | Shit, my guns are dead, missiles are dead too. | radio; m03_airassault; plays by radio; original 2.71 s |
| `vo_darn_sittduck` | darnell | Come on Dekard, we're sitting ducks here! | radio; m03_airassault; plays by radio; original 2.31 s |
| `vo_darn_firingweback` | darnell | [shouting] Firing! We're back up! | radio; m03_airassault; plays by radio; original 1.75 s |
| `vo_darn_ishldbrt` | darnell | I should've brought my shotgun for this shit. | human; m04_prison, Darnell +use; original 2.02 s |
| `vo_darn_justlikeold` | darnell | Just like the good old days eh Deckard? | human; m04_prison, Darnell +use; original 1.64 s |
| `vo_darn_letsgetmov` | darnell | [shouting] Let's get movin! | human; m04_prison, Darnell +use; original 0.95 s |
| `vo_darn_shittrig` | darnell | Shit, they triggered the alarm. | human; m04_prison; original 1.79 s |
| `vo_darn_ifoundh` | darnell | I found the hatch. | human; m04_prison; original 1.07 s |
| `vo_darn_overhere3` | darnell | Over here. | human; m04_prison; original 0.88 s |
| `vo_darn_thistunn` | darnell | This tunnel is some kind of heat exchanger, your cold cannon should allow you to bypass the high temperature exhaust. | human; m04_prison; original 4.92 s |
| `vo_darn_imonit` | darnell | I'm on it. Cover me. | human; m04_prison; original 1.23 s |
| `vo_darn_iseeit` | darnell | I see it. | radio; m04_prison; plays by radio; original 0.72 s |
| `vo_darn_gettclose` | darnell | Getting close. | radio; m04_prison; plays by radio; original 0.76 s |
| `vo_darn_almostthr` | darnell | Almost there. | radio; m04_prison; plays by radio; original 0.84 s |
| `vo_darn_gotitkeep` | darnell | Got it. Keep 'em off me 'til I get back. | radio; m04_prison; plays by radio; original 1.97 s |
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
| `vo_darn_foxmeet` | darnell | Dekard, Tak needs to stay at the control terminal if he's going to keep tracking Strauss. Navajas and I will hold this position with him. I've sent Mitchell and a member of Fox squad to meet up with you. | radio; m04_prison; plays by radio; original 8.68 s |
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
| `vo_darn_reactcrit` | darnell | If those reactors go critical; it's gonna blow a crater in this place a half mile wide. | radio; m07_race; plays by radio; original 3.65 s |
| `vo_darn_ihopeshipt` | darnell | [sad] I hope everybody got out before the ship went up. | radio; m07_race; plays by radio; original 2.0 s |
| `vo_darn_haulassdeklk` | darnell | Haul ass Dekard, the locks are closing! | radio; m07_race; plays by radio; original 1.86 s |
| `vo_darn_gettocryo` | darnell | Get to the Cryogenics facility as fast as possible Dekard! | radio; m07_race; plays by radio; original 2.65 s |
| `vo_darn_sargeem` | darnell | Sarge, I've got residual EM interference wrecking havoc with my guidance systems. Me and the rest of Anchor squad are taking the secondary approach vector. | radio; m07_race; plays by radio; original 6.75 s |
| `vo_darn_shitlock` | darnell | Shit, the lock is closed! Dekard didn't make it! | radio; m07_race; plays by radio; original 2.48 s |
| `vo_darn_harvest` | darnell | [shouting] Harvester! | radio; m07_race; original 0.88 s |
| `vo_darn_wealmost` | darnell | We're almost to the Cryogenics facility, ETA three minutes. | radio; m07_race; plays by radio; original 3.0 s |
| `vo_darn_lookout2` | darnell | [shouting] Look out! | radio; m07_race; original 0.74 s |
| `vo_darn_private` | darnell | [cocky] This a private party or is anyone invited? | radio; m08_cryo; plays by radio; original 1.95 s |
| `vo_darn_aliveprime` | darnell | Alive and Prime-Time, Tak. It was tough ride, though, we lost a few men en route. We've already split formation, and my fireteam's already headed your way | radio; m08_cryo; plays by radio; original 7.34 s |
| `vo_darn_whatmattb` | darnell | [cocky] What's the matter, boys? Things get a little drafty and you come crying to Uncle Darnell. So, you gonna thank me now, or later. | radio; m08_cryo; plays by radio; original 6.2 s |
| `vo_darn_solaterthn` | darnell | [sarcastic] So... later then. | radio; m08_cryo; plays by radio; original 1.7 s |
| `vo_darn_therecryoc` | darnell | There... the cryocene should be clearing. | radio; m08_cryo; plays by radio; original 2.05 s |
| `vo_darn_noprobfiretm` | darnell | No problem, my fireteam is moving ahead, we should meet up shortly | radio; m08_cryo; plays by radio; original 3.32 s |
| `vo_darn_holyshitcold` | darnell | [laughs] Holy shit is it cold in here. Dekard, I guess it's your turn to save my ass. Damn, karma's a bitch. Now, don't go thinking that - What the hell is that? | radio; m08_cryo; plays by radio; original 9.13 s |
| `vo_darn_die` | darnell | [screams in agony] Arrrghh! | radio; m08_cryo; original 0.95 s |
| `vo_darn_pain3` | darnell | [grunts in pain] Hngh! | human; combat bark (pain); openQ4 original line, no alpha recording |
| `vo_darn_pain4` | darnell | [pained grunt] Agh! Damn it! | human; combat bark (pain); openQ4 original line, no alpha recording |
| `vo_darn_die2` | darnell | [screams in agony] Aaarrgh! | human; combat bark (death); openQ4 original line, no alpha recording |
| `vo_darn_die3` | darnell | [dying groan] Ugh... damn... | human; combat bark (death); openQ4 original line, no alpha recording |
| `vo_darn_die4` | darnell | [cries out in agony] Nnnaargh! | human; combat bark (death); openQ4 original line, no alpha recording |
| `vo_darn_contact` | darnell | [shouting] Contact! Light 'em up! | human; combat bark (enemy_default); openQ4 original line, no alpha recording |
| `vo_darn_whowants` | darnell | [shouting, cocky] Come on! Who wants some?! | human; combat bark (enemy_default); openQ4 original line, no alpha recording |
| `vo_darn_uptop` | darnell | [shouting] Up top! They're up high! | human; combat bark (enemy_high); openQ4 original line, no alpha recording |
| `vo_darn_contleft` | darnell | [shouting] Contact left! | human; combat bark (enemy_left); openQ4 original line, no alpha recording |
| `vo_darn_onleft` | darnell | [shouting] On your left, Dekard! | human; combat bark (enemy_left); openQ4 original line, no alpha recording |
| `vo_darn_rightside` | darnell | [shouting] Right side! Right side! | human; combat bark (enemy_right); openQ4 original line, no alpha recording |
| `vo_darn_onright` | darnell | [shouting] They're comin' in on the right! | human; combat bark (enemy_right); openQ4 original line, no alpha recording |
| `vo_darn_behindus` | darnell | [shouting] Behind us! | human; combat bark (enemy_back); openQ4 original line, no alpha recording |
| `vo_darn_checksix` | darnell | [shouting] Dekard, check your six! | human; combat bark (enemy_back); openQ4 original line, no alpha recording |
| `vo_darn_mandown` | darnell | [shouting] Man down! Damn it! | human; combat bark (mandown); openQ4 original line, no alpha recording |
| `vo_darn_gotours` | darnell | [angry] They got one of ours! | human; combat bark (mandown); openQ4 original line, no alpha recording |
| `vo_darn_lostmarine` | darnell | [shouting] We lost a marine! Keep firin'! | human; combat bark (mandown); openQ4 original line, no alpha recording |
| `vo_darn_gotone` | darnell | [laughs] Ha! Got one! | human; combat bark (victory); openQ4 original line, no alpha recording |
| `vo_darn_talkinabout` | darnell | [cocky] That's what I'm talkin' about! | human; combat bark (victory); openQ4 original line, no alpha recording |
| `vo_darn_scratchone` | darnell | [shouting] Scratch one Strogg! | human; combat bark (victory); openQ4 original line, no alpha recording |
| `vo_darn_whosnext` | darnell | [taunting] Who's next?! | human; combat bark (victory); openQ4 original line, no alpha recording |
| `vo_darn_downyougo` | darnell | [satisfied] Down you go. | human; combat bark (victory); openQ4 original line, no alpha recording |
| `vo_darn_niceshotsarge` | darnell | [impressed] Nice shot, Sarge! | human; combat bark (niceshot); openQ4 original line, no alpha recording |
| `vo_darn_hellyeah` | darnell | [laughs] Hell yeah, Dekard! Keep 'em comin'! | human; combat bark (niceshot); openQ4 original line, no alpha recording |
| `vo_darn_watchfire` | darnell | [shouting] Whoa! Watch your fire! | human; combat bark (checkfire); openQ4 original line, no alpha recording |
| `vo_darn_onyourside` | darnell | [annoyed] Hey! I'm on your side, Dekard! | human; combat bark (checkfire); openQ4 original line, no alpha recording |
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

#### Awakening Tak re-voiced (365 clips, 19644 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `vo_tak_heycorptak` | tak | [cocky] Hey Corporal! The name is Tak. And unlike some grunts, Sci-Tech is always ready to go. | human; m01_stranarus_trench; original 4.53 s |
| `vo_tak_yessir1` | tak | [shouting] Yes sir! | human; m01_stranarus_trench; original 0.72 s |
| `vo_tak_linesec` | tak | [shouting] Line secure! | human; m01_stranarus_trench; original 0.91 s |
| `vo_tak_okmitchout` | tak | [shouting] Okay Mitchell, you're out! Go! | human; m01_stranarus_trench; original 1.81 s |
| `vo_tak_outsecsarge` | tak | I'll have you out in a second sarge. | human; m01_stranarus_trench; original 1.7 s |
| `vo_tak_almostth` | tak | Almost there. | human; m01_stranarus_trench; original 0.77 s |
| `vo_tak_gotitdek` | tak | [shouting] Got it! Dekard, let's go! | human; m01_stranarus_trench; original 1.56 s |
| `vo_tak_dek1` | tak | [shouting] Dekard! | human; m01_stranarus_trench; original 0.61 s |
| `vo_tak_dekthiswy` | tak | [shouting] Dekard, This way! | human; m01_stranarus_trench; original 1.22 s |
| `vo_tak_quiteop` | tak | Quite an operation for your first command eh Sarge? | human; m01_stranarus_trench, Tak +use; original 2.5 s |
| `vo_tak_marksregrp` | tak | Markswell wants us to regroup. | human; m01_stranarus_trench, Tak +use; original 1.7 s |
| `vo_tak_dntrecallsci` | tak | [sarcastic] I don't recall the Sci-Tech job description including anything like this | human; m01_stranarus_trench, Tak +use; original 3.3 s |
| `vo_tak_strg1` | tak | [shouting] Strogg! | human; m01_stranarus_trench; original 0.85 s |
| `vo_tak_openfr1` | tak | [shouting] Open Fire! | human; m01_stranarus_trench; original 1.05 s |
| `vo_tak_lookout1` | tak | [shouting] Look out! | human; m01_stranarus_trench; original 0.77 s |
| `vo_tak_deklkout1` | tak | [shouting] Dekard! Look out! | human; m01_stranarus_trench; original 0.94 s |
| `vo_tak_kpmov2` | tak | [shouting] Keep moving, we're almost there! | human; m01_stranarus_trench; original 1.4 s |
| `vo_tak_almsthr2` | tak | Almost there. | human; m01_stranarus_trench; original 1.02 s |
| `vo_tak_tkcov2` | tak | [shouting] Take cover! | human; m01_stranarus_trench; original 0.87 s |
| `vo_tak_strgturrs2` | tak | The Strogg turrets are on us, get down! | human; m01_stranarus_trench; original 2.27 s |
| `vo_tak_letsgetwlk` | tak | Let's get to those walkers. | human; m01_stranarus_trench, Tak +use; original 1.55 s |
| `vo_tak_letsget1walk` | tak | Let's get to that walker. | human; m01_stranarus_trench, Tak +use; original 1.18 s |
| `vo_tak_ihopethosewl` | tak | I hope those walkers aren't too beat up | human; m01_stranarus_trench, Tak +use; original 1.72 s |
| `vo_tak_ihopethat` | tak | I hope that walker isn't too beat up | human; m01_stranarus_trench, Tak +use; original 1.86 s |
| `vo_tak_weneedmvsrg` | tak | We need to keep moving Sarge. | human; m01_stranarus_trench, Tak +use; original 1.56 s |
| `vo_tak_alwaysblow` | tak | [teasing] Always trying to blow something up eh Navajas? I'll get it open. | human; m01_stranarus_trench; original 3.19 s |
| `vo_tak_gimmeasec` | tak | Gimme a second. | human; m01_stranarus_trench; original 1.02 s |
| `vo_tak_therewego` | tak | There we go. See no need for | human; m01_stranarus_trench; original 1.53 s |
| `vo_tak_whoa` | tak | [surprised] Whoa! | human; m01_stranarus_trench; original 0.71 s |
| `vo_tak_whewcls` | tak | [relieved] Whew, that was close! | human; m01_stranarus_trench; original 1.35 s |
| `vo_tak_whattht` | tak | What's that? | human; m01_stranarus_trench; original 0.8 s |
| `vo_tak_strggweapnseen` | tak | [curious] This is a Strogg weapon I've never seen before, some kind of cold fire cannon. Here Sarge, I'm sure you can make better use of this than I can. | human; m01_stranarus_trench; original 6.48 s |
| `vo_tak_notfrmhr` | tak | Not from here. This terminal is shot. | human; m01_stranarus_trench; original 2.23 s |
| `vo_tak_letmegetbr` | tak | Let me get this bridge up. | human; m01_stranarus_trench; original 1.04 s |
| `vo_tak_almskeepoff` | tak | Almost got it. Keep em off me! | human; m01_stranarus_trench; original 1.71 s |
| `vo_tak_navaclrdeb` | tak | Navajas, can you clear this debris? | human; m01_stranarus_trench; original 1.84 s |
| `vo_tak_getttherdiff` | tak | Getting there's going to be difficult. Strogg resistance is intense. | human; m01_stranarus_trench; original 3.07 s |
| `vo_tak_thatcoldfire` | tak | Dekard, that cold fire Strogg weapon should be able to tame this fire. | human; m01_stranarus_trench; original 3.4 s |
| `vo_tak_dekclrfirecld` | tak | Dekard, you can clear this fire with that Strogg cold fire weapon. | human; m01_stranarus_trench; original 3.07 s |
| `vo_tak_goodjbdek` | tak | [shouting] Good job Dekard! | human; m01_stranarus_trench; original 1.25 s |
| `vo_tak_ltrazor16` | tak | Lieutenant, we've located the Razor 16 dropship, no survivors. | human; m01_stranarus_trench; original 3.65 s |
| `vo_tak_whthelltht` | tak | What the hell is that thing?! | human; m01_stranarus_trench; original 1.45 s |
| `vo_tak_thertheyr` | tak | There they are. | human; m01_stranarus_trench; original 0.99 s |
| `vo_tak_thereitis` | tak | There it is. | human; m01_stranarus_trench; original 0.88 s |
| `vo_tak_nahweapgonline` | tak | Nah, the weapon and guidance systems are still on line on this one. The actuators are shot, though, and this thing's not going anywhere until the drive pistons are getting power. It'll shoot, but it won't walk. I'll Take care of that last part; you guys keep the Strogg of me. | human; m01_stranarus_trench; original 12.84 s |
| `vo_tak_nahweapgon2` | tak | Nah, the weapon and guidance systems are still on line. The actuators are shot, though, and this thing's not going anywhere until the drive pistons are getting power. It'll shoot, but it won't walk. I'll Take care of that last part; you guys keep the Strogg of me. | human; m01_stranarus_trench; original 11.9 s |
| `vo_tak_gotit1` | tak | Got it. | human; m01_stranarus_trench; original 0.47 s |
| `vo_tak_dekgetwlk` | tak | Dekard! Get in the walker, the weapons are working! | human; m01_stranarus_trench; original 2.46 s |
| `vo_tak_okactuator` | tak | Okay, I got the actuator patched. I'm routing power to the drive pistons now. | human; m01_stranarus_trench; original 3.66 s |
| `vo_tak_pwr25` | tak | Power at twenty-five percent. | human; m01_stranarus_trench; original 1.53 s |
| `vo_tak_pwr50` | tak | We're at fifty percent. | human; m01_stranarus_trench; original 1.21 s |
| `vo_tak_pwr75` | tak | Almost there, seventy-five percent. | human; m01_stranarus_trench; original 1.92 s |
| `vo_tak_drivepist` | tak | Drive pistons are active. I just need to realign the hydraulic governor and - | human; m01_stranarus_trench; original 3.45 s |
| `vo_tak_walknrlyfun` | tak | Walker's nearly functional, Sir. | human; m01_stranarus_trench; original 1.65 s |
| `vo_tak_walknumonefun` | tak | Walker number one nearly functional, Sir. | human; m01_stranarus_trench; original 2.05 s |
| `vo_tak_rogerthat` | tak | Roger that. | human; m01_stranarus_trench; original 1.0 s |
| `vo_tak_dekgoodtogo` | tak | Dekard, you're good to go. Navajas and I will meet back with Falcon Squad. Take the Walker through the supply tunnel and meet us back outside. Be careful- this thing's patched up, but it won't take much of a beating. | human; m01_stranarus_trench; original 9.89 s |
| `vo_tak_goodholdwlk` | tak | You're good to go, Dekard. Hold on, let me see if I can get this other walker up quickly. | human; m01_stranarus_trench; original 4.18 s |
| `vo_tak_thiswlkbetter` | tak | [excited] This walker is in much better shape! | radio; m01_stranarus_trench; plays by radio; original 2.0 s |
| `vo_tak_keepoff2` | tak | [shouting] Keep them off me! | human; m01_stranarus_trench; original 1.11 s |
| `vo_tak_babyalive` | tak | [excited] This baby is alive again! | radio; m01_stranarus_trench; plays by radio; original 1.63 s |
| `vo_tak_okdekpoint` | tak | Okay Dekard, let's go, you take point! | radio; m01_stranarus_trench; plays by radio; original 2.23 s |
| `vo_tak_ltsgo2` | tak | [shouting] Let's go! | human; m01_stranarus_trench; plays by radio; also spoken face to face, so dry with a radio copy; original 0.93 s |
| `vo_tak_turrdis` | tak | [shouting] Turret disabled! | human; m01_stranarus_trench; original 1.27 s |
| `vo_tak_igotone2` | tak | [shouting] I got one! | human; m01_stranarus_trench; original 0.81 s |
| `vo_tak_turrdown` | tak | [shouting] Turrets are down! | radio; m01_stranarus_trench; plays by radio; original 1.27 s |
| `vo_tak_tre_moving` | tak | Moving | human; m01_stranarus_trench; original 0.86 s |
| `vo_tak_tre_moving2` | tak | I'm moving | human; m01_stranarus_trench; original 0.86 s |
| `vo_tak_tre_dekardgo` | tak | [shouting] Dekard's goin' for it! | human; m01_stranarus_trench; original 1.1 s |
| `vo_tak_tre_rightbehind` | tak | [shouting] Right behind you Dekard! | human; m01_stranarus_trench; original 1.28 s |
| `vo_tak_tre_goatlas` | tak | [shouting] Go Atlas! | human; m01_stranarus_trench; original 0.89 s |
| `vo_tak_tre_stop` | tak | [shouting] Dekard! Stop! | human; m01_stranarus_trench; original 1.21 s |
| `vo_tak_tre_shitwalker` | tak | Shit! That walker is blocking our path! | human; m01_stranarus_trench; original 1.94 s |
| `vo_tak_tre_needocver` | tak | [shouting] Dekard, we need cover! | human; m01_stranarus_trench; the alpha never recorded it |
| `vo_tak_tre_urgmove` | tak | [straining hard] Urrghh! | human; m01_stranarus_trench; original 0.58 s |
| `vo_tak_tre_legstuck` | tak | Damn, it's stuck in the ground, lift it up! | human; m01_stranarus_trench; original 1.96 s |
| `vo_dar_tre_urgmove2` | tak | [straining hard] Urghhh! | human; m01_stranarus_trench; original 1.03 s |
| `vo_tak_tre_legmoved` | tak | [shouting] Leg is moved! Let's go! | human; m01_stranarus_trench; original 1.35 s |
| `vo_tak_tre_secdoor` | tak | This security door can't be opened from here. | human; m01_stranarus_trench; original 1.97 s |
| `vo_tak_tre_accesspanel` | tak | Access panel has to be nearby | human; m01_stranarus_trench; original 1.87 s |
| `vo_tak_tre_lockedout` | tak | This is the right panel for that door, but it's been locked out from that security room. | human; m01_stranarus_trench; original 3.1 s |
| `vo_tak_tre_hallwayfire` | tak | I've opened the door leading to the security room, but the hallway is on fire. | human; m01_stranarus_trench; original 3.07 s |
| `vo_tak_tre_stroggweapon` | tak | You should be able to get through there with that Strogg freezing weapon. | human; m01_stranarus_trench; original 2.47 s |
| `vo_tak_tre_stroggweapon2` | tak | You should be able to get through there with your cold cannon. | human; m01_stranarus_trench; original 2.12 s |
| `vo_tak_tre_bypassremind` | tak | Dekard, I can't get that door open until you bypass the lockouts. | human; m01_stranarus_trench; original 2.87 s |
| `vo_tak_tre_holdup` | tak | [shouting] Dekard, what's the hold up! | human; m01_stranarus_trench; original 1.67 s |
| `vo_tak_tre_bypassremind2` | tak | Dekard, come on! Bypass that security lockout so we can proceed! | human; m01_stranarus_trench; original 3.0 s |
| `vo_tak_tre_thatdidit` | tak | Okay, that did it, I can get this door open now. | human; m01_stranarus_trench; original 2.1 s |
| `vo_tak_tre_getback` | tak | Dekard, We'll open the door once you get back here. | human; m01_stranarus_trench; original 2.24 s |
| `vo_tak_tre_waiting` | tak | Sarge, we are waiting on you to get back before proceeding! | human; m01_stranarus_trench; original 2.37 s |
| `vo_tak_tre_opening` | tak | [shouting] Okay, opening the door! | human; m01_stranarus_trench; original 1.3 s |
| `vo_tak_holdupdek` | tak | Hold up Dekard, the boys in Atlas squad showed me how to increase effective yield on their grenade launchers, give me yours and I'll do the same. | human; m02_trian; original 6.15 s |
| `vo_tak_okdngren` | tak | Okay, done - now your grenades will have a larger concussive blast. | human; m02_trian; original 4.34 s |
| `vo_tak_strgmine` | tak | The Strogg mine and process pure Trianthinide at this facility. | human; m02_trian, Tak +use; original 3.14 s |
| `vo_tak_triandamn` | tak | Trianthinide is a damn unstable element, like plutonium, they use it as a volatile power source. | human; m02_trian, Tak +use; original 4.84 s |
| `vo_tak_whenplcgo` | tak | When this place goes up, it's going to leave a giant crater. | human; m02_trian, Tak +use; original 2.57 s |
| `vo_tak_holshitdead` | tak | [surprised] Holy shit, I thought everybody on that Razor dropship was dead? | human; m02_trian; original 3.45 s |
| `vo_tak_letmegetdr` | tak | Let me get this door open. | human; m02_trian; original 1.49 s |
| `vo_tak_done3` | tak | Done | human; m02_trian; original 0.59 s |
| `vo_tak_hmmletmesee` | tak | Hmm, let me see, getting this to fire should be easy enough... Done. | human; m02_trian; original 5.11 s |
| `vo_tak_herekedshoots` | tak | [excited] Here Dekard, this looks like it shoots Trianthinide bolts, should do quite a bit of damage. | human; m02_trian; original 4.07 s |
| `vo_tak_yessir2` | tak | Yes sir. | human; m02_trian; original 0.88 s |
| `vo_tak_genat175` | tak | Generators are at 175% | human; m02_trian; original 2.28 s |
| `vo_tak_genreachcrit` | tak | Generators reaching critical level. | human; m02_trian; original 2.0 s |
| `vo_tak_thatgenfall` | tak | That's it, the generators are failing. | human; m02_trian; original 1.81 s |
| `vo_tak_gen1failred` | tak | Generator 1 has failed. | human; m02_trian; original 1.56 s |
| `vo_tak_andgen2fail` | tak | and...Generator 2 has failed. Razor should be able to finish their objective. | human; m02_trian; original 4.18 s |
| `vo_tak_letsmvdrn` | tak | Let's move, Darnell and Mitchell need our help | human; m02_trian, Tak +use; original 2.09 s |
| `vo_tak_sothisfirst` | tak | So this is your first command? | human; m02_trian, Tak +use; original 1.8 s |
| `vo_tak_darnearth` | tak | Darnell told me about what you guys did back on Earth. Pretty impressive. | human; m02_trian, Tak +use; original 3.35 s |
| `vo_tak_wowtermseen` | tak | [curious] Wow, this terminal is older than anything I've seen before. Keep me covered guys, while I try to access this antique | human; m02_trian; original 5.02 s |
| `vo_tak_keepemoff` | tak | [shouting] Keep 'em off me! | human; m02_trian; original 1.19 s |
| `vo_tak_ltaccord` | tak | Lieutenant, according to the data I'm seeing here, there is a Nexus access point in this facility that doesn't contain any data lockouts of any kind. If we can locate that access terminal, we will have found a serious hole in the Strogg network. We could get our hands on info about the Strogg that nobody has seen before. | radio; m02_trian; plays by radio; original 15.14 s |
| `vo_tak_whoawallsraw` | tak | Whoa, these walls contain raw exposed Trianthinide veins. We need to watch our fire in here- hitting any of these veins could light up this entire facility. | human; m02_trian; original 8.53 s |
| `vo_tak_weneedfing` | tak | We need to find that access point. | human; m02_trian, Tak +use; original 1.68 s |
| `vo_tak_ificanget` | tak | [excited] If I can get open access to the Nexus, it could change the tide of this war! | human; m02_trian, Tak +use; original 3.63 s |
| `vo_tak_watchfire` | tak | [shouting] Watch your fire! | human; m02_trian; original 0.98 s |
| `vo_tak_trianthuns` | tak | Trianthinide is very unstable, check your targets! | human; m02_trian; original 2.7 s |
| `vo_tak_ok3` | tak | Okay | human; m02_trian; original 1.27 s |
| `vo_tak_noidntsee` | tak | No, I don't see an access panel, this door is controlled remotely. | human; m02_trian; original 3.18 s |
| `vo_tak_comnexus` | tak | Come on Dekard, the Nexus access point should be close. | human; m02_trian; original 3.01 s |
| `vo_tak_ifnavabr` | tak | If Navajas was here, we could breach this door. | human; m02_trian, Tak +use; original 2.33 s |
| `vo_tak_speaknava` | tak | Speaking of Navajas, don't mind him, he lost a lot of friends back on Earth. | human; m02_trian, Tak +use; original 3.91 s |
| `vo_tak_anyboderth` | tak | Navajas takes a while to warm up to anybody that was part of the Earth defensive. | human; m02_trian, Tak +use; original 3.82 s |
| `vo_tak_hmmnexacc` | tak | Hmm, the Nexus access point is in the adjacent room, but the door is momentary. Shit, Dekard, I can get the door open from here, but you're going to have to get in there and access the terminal. I can't get to it from here. | human; m02_trian; original 11.03 s |
| `vo_tak_lkarounddek` | tak | Look around Dekard, the Nexus access point should be easy to find. | radio; m02_trian; plays by radio; original 2.97 s |
| `vo_tak_ltdeki` | tak | Lieutenant, Dekard and I are about to download the data from the Nexus access point | radio; m02_trian; plays by radio; original 3.51 s |
| `vo_tak_rogdek3` | tak | Roger that, Dekard. | radio; m02_trian; plays by radio; original 1.49 s |
| `vo_tak_gooddataacc` | tak | Okay, good, I can see the data you are accessing now, keep navigating. | radio; m02_trian; plays by radio; original 3.45 s |
| `vo_tak_swtmoth` | tak | [shocked] Sweet Mother! What did you do Dekard? | radio; m02_trian; plays by radio; original 2.26 s |
| `vo_tak_keepopensome` | tak | [excited] Keep it up.. You've opened up something.. I'm getting a data stream that's like nothing I've ever seen before. This is amazing! | radio; m02_trian; plays by radio; original 6.73 s |
| `vo_tak_almostdown` | tak | [alarmed] I'm almost done with this download, oh shit... Dekard! Something huge is coming your way! | radio; m02_trian; plays by radio; original 5.05 s |
| `vo_tak_thatdatserious` | tak | [alarmed] That data has set off a serious alarm... something's coming your way! Move out! Move out! | radio; m02_trian; plays by radio; original 4.72 s |
| `vo_tak_holysht` | tak | [shocked] Holy shit! Look at the size of that thing?! | human; m02_trian; original 2.57 s |
| `vo_tak_yessfalc` | tak | [excited] Yes sir, once we're on the Falcon, I'll start pushing this data to the MCC. I need to spend a little time with the data, but this stuff is gold. | human; m02_trian; original 7.06 s |
| `vo_tak_sciconftac` | tak | Sci-tech confirmed what I suspected. The data contains tactical information about the Strogg that nobody has seen before. Most of it is encrypted. They're trying to get in touch with Rhino Squad's tech, Strauss. He's one of 3 techs in the entire SMC that can decrypt Strogg data like this, and the only one that's currently dirtside. | human; m03_airassault; original 16.89 s |
| `vo_tak_straussconv` | tak | Strauss was in one of those convoys- without him, this data is worthless! | human; m03_airassault; original 4.05 s |
| `vo_tak_straussalive` | tak | Strauss. Strauss is alive? | human; m03_airassault; original 2.2 s |
| `vo_tak_sarge1` | tak | Sarge? | radio; m03_airassault, Tak +use; original 0.74 s |
| `vo_tak_dektherealot` | tak | Dekard, there are a lot of incoming targets! | radio; m03_airassault, Tak +use; original 1.96 s |
| `vo_tak_tacnavready` | tak | Tactical and Navigation ready. | radio; m03_airassault; original 1.6 s |
| `vo_tak_tactnavradar` | tak | Tactical, Navigation and Radar ready. | radio; m03_airassault; plays by radio; original 2.1 s |
| `vo_tak_we75clk` | tak | We're 75 clicks from target. | radio; m03_airassault; plays by radio; original 1.66 s |
| `vo_tak_strgairbursts` | tak | [shouting] Strogg air bursts inbound! | radio; m03_airassault; plays by radio; original 1.72 s |
| `vo_tak_hol60inb` | tak | [shocked] Holy... We have almost sixty inbound Strogg targets! All heading to intercept! | radio; m03_airassault; plays by radio; original 4.45 s |
| `vo_tak_50targ` | tak | [shouting] 50 Strogg targets remaining! | radio; m03_airassault; plays by radio; original 1.49 s |
| `vo_tak_40targ` | tak | [shouting] 40 Strogg fighters left! | radio; m03_airassault; plays by radio; original 1.38 s |
| `vo_tak_30targ` | tak | [shouting] 30 Strogg targets remaining! | radio; m03_airassault; plays by radio; original 1.57 s |
| `vo_tak_15targ` | tak | [shouting] 15 Strogg targets still inbound! | radio; m03_airassault; plays by radio; original 1.75 s |
| `vo_tak_5targ` | tak | We are getting close marines, there are only 5 Strogg targets on radar! | radio; m03_airassault; plays by radio; original 3.33 s |
| `vo_tak_nastyfire` | tak | We've got a nasty fire back here! | radio; m03_airassault; plays by radio; original 1.68 s |
| `vo_tak_firespread` | tak | The fire has spread to the cargo! | radio; m03_airassault; plays by radio; original 1.5 s |
| `vo_tak_holyshit2` | tak | [shouting] Holy shit! | radio; m03_airassault; plays by radio; original 0.78 s |
| `vo_tak_suppdead` | tak | Suppression system is dead, damnit, nothing! | radio; m03_airassault; plays by radio; original 2.15 s |
| `vo_tak_trianthtoohot` | tak | That Trianthinide is still too hot, I'm dumping the cargo. Stand clear of the cargo ramp! | radio; m03_airassault; plays by radio; original 3.97 s |
| `vo_tak_cargoaway` | tak | [shouting] Cargo away! | radio; m03_airassault; plays by radio; original 1.16 s |
| `vo_tak_stroggtrginb` | tak | [shouting] Strogg targets inbound! | radio; m03_airassault; original 1.58 s |
| `vo_tak_strggflyers12low` | tak | [shouting] Strogg flyers, 12 o'clock low! | radio; m03_airassault; plays by radio; original 2.07 s |
| `vo_tak_targs2oclock` | tak | [shouting] Targets at 2 o'clock! | radio; m03_airassault; plays by radio; original 1.4 s |
| `vo_tak_fly3oclock` | tak | [shouting] Flyers at 3 o'clock! | radio; m03_airassault; plays by radio; original 1.39 s |
| `vo_tak_inb5oclock` | tak | [shouting] Inbound, 5 o'clock! | radio; m03_airassault; original 1.32 s |
| `vo_tak_flyerson6` | tak | [shouting] Flyers on our 6! | radio; m03_airassault; plays by radio; original 1.31 s |
| `vo_tak_cont8oclock` | tak | [shouting] Contact, 8 o'clock! | radio; m03_airassault; plays by radio; original 1.48 s |
| `vo_tak_flyers9oclock` | tak | [shouting] Flyers, 9 o'clock! | radio; m03_airassault; plays by radio; original 1.61 s |
| `vo_tak_contact10oclock` | tak | [shouting] Contact, 10 o'clock! | radio; m03_airassault; plays by radio; original 1.55 s |
| `vo_tak_incoming12oclock` | tak | [shouting] Incoming, 12 o'clock! | radio; m03_airassault; original 1.61 s |
| `vo_tak_strgvec90m315` | tak | Strogg flyers, vector 90 mark 315! | radio; m03_airassault; original 4.17 s |
| `vo_tak_targsb135m315` | tak | [shouting] Targets bearing 135 mark 315! | radio; m03_airassault; original 3.45 s |
| `vo_tak_flyers180m380` | tak | [shouting] Flyers at 180 mark 380! | radio; m03_airassault; original 3.1 s |
| `vo_tak_inbound225m300` | tak | [shouting] Inbound, 225 mark 300! | radio; m03_airassault; original 3.33 s |
| `vo_tak_flyersi270m315` | tak | [shouting] Flyers vector 270 mark 315! | radio; m03_airassault; original 4.01 s |
| `vo_tak_contact315m380` | tak | [shouting] Contact, bearing 315 mark 380! | radio; m03_airassault; original 4.09 s |
| `vo_tak_flyersiv360m315` | tak | [shouting] Flyers, vector 360 mark 315! | radio; m03_airassault; original 4.15 s |
| `vo_tak_contact45m330` | tak | [shouting] Contact, 45 mark 330! | radio; m03_airassault; original 3.05 s |
| `vo_tak_incomingv90` | tak | [shouting] Incoming, vector 90! | radio; m03_airassault; original 2.02 s |
| `vo_tak_targb135` | tak | [shouting] Targets bearing 135! | radio; m03_airassault; original 1.97 s |
| `vo_tak_flyersv180` | tak | [shouting] Flyers at vector 180! | radio; m03_airassault; original 2.26 s |
| `vo_tak_inboundv225` | tak | [shouting] Inbound, vector 225! | radio; m03_airassault; original 2.15 s |
| `vo_tak_flyersv270m315` | tak | [shouting] Flyers vector 270! | radio; m03_airassault; original 2.39 s |
| `vo_tak_contactb315` | tak | [shouting] Contact, bearing 315! | radio; m03_airassault; original 2.52 s |
| `vo_tak_flyersv360m315` | tak | [shouting] Flyers, vector 360! | radio; m03_airassault; original 2.23 s |
| `vo_tak_contactv45` | tak | [shouting] Contact, vector 45! | radio; m03_airassault; original 2.33 s |
| `vo_tak_dest12oclock` | tak | [shouting] Strogg destroyers, 12 o'clock high! | radio; m03_airassault; original 2.34 s |
| `vo_tak_dest2oclock` | tak | [shouting] Destroyers at 2 o'clock high! | radio; m03_airassault; plays by radio; original 1.99 s |
| `vo_tak_dest3oclock` | tak | [shouting] Destroyers at 3 o'clock high! | radio; m03_airassault; original 1.96 s |
| `vo_tak_dest5oclock` | tak | Inbound Destroyer at 5 o'clock high! | radio; m03_airassault; original 2.37 s |
| `vo_tak_dest6oclock` | tak | [shouting] Destroyers on our high 6! | radio; m03_airassault; original 1.88 s |
| `vo_tak_dest8oclock` | tak | [shouting] Destroyers, 8 o'clock high! | radio; m03_airassault; original 1.91 s |
| `vo_tak_dest9oclock` | tak | [shouting] Destroyers, 9 o'clock high! | radio; m03_airassault; original 2.03 s |
| `vo_tak_dest10oclock` | tak | [shouting] Destroyers, 10 o'clock high! | radio; m03_airassault; original 1.71 s |
| `vo_tak_dest12oclock2` | tak | [shouting] Destroyers, 12 o'clock high! | radio; m03_airassault; original 1.88 s |
| `vo_tak_flyersv90m45` | tak | Strogg flyers, vector 90 mark 45! | radio; m03_airassault; original 3.24 s |
| `vo_tak_targs135m35` | tak | [shouting] Targets bearing 135 mark 35! | radio; m03_airassault; original 3.04 s |
| `vo_tak_flyers180m50` | tak | [shouting] Flyers at 180 mark 50! | radio; m03_airassault; original 2.8 s |
| `vo_tak_inbound225m45` | tak | [shouting] Inbound, 225 mark 45! | radio; m03_airassault; original 2.8 s |
| `vo_tak_flyersv270m45` | tak | [shouting] Flyers vector 270 mark 45! | radio; m03_airassault; original 3.5 s |
| `vo_tak_contact315m50` | tak | [shouting] Contact, bearing 315 mark 50! | radio; m03_airassault; original 3.81 s |
| `vo_tak_flyers360m45` | tak | [shouting] Flyers, vector 360 mark 45! | radio; m03_airassault; original 3.72 s |
| `vo_tak_contact45m30` | tak | [shouting] Contact, 45 mark 30! | radio; m03_airassault; original 2.75 s |
| `vo_tak_multtargallq` | tak | [shouting] Multiple targets! All quadrants! | radio; m03_airassault; plays by radio; original 2.07 s |
| `vo_tak_toomany` | tak | There are too many of 'em! | radio; m03_airassault; original 1.14 s |
| `vo_tak_multtargallvec` | tak | [shouting] Multiple targets! All vectors! | radio; m03_airassault; original 2.07 s |
| `vo_tak_theyeveryw` | tak | [shouting] They're everywhere! | radio; m03_airassault; plays by radio; original 1.26 s |
| `vo_tak_shitpassair` | tak | Shit, we're passing through some active air defense batteries! | radio; m03_airassault; original 2.98 s |
| `vo_tak_incomingairdef` | tak | [shouting] Incoming air defense fire! | radio; m03_airassault; plays by radio; original 1.8 s |
| `vo_tak_dekareyourmiss` | tak | Dekard, are your missile targeting systems working? I don't see you using missiles at all! | radio; m03_airassault; original 4.46 s |
| `vo_tak_hullbrmain` | tak | We've got a hull breach in main cabin, structure is holding. | radio; m03_airassault; plays by radio; original 2.94 s |
| `vo_tak_hullstrssmax` | tak | Hull stress is approaching maximum. | radio; m03_airassault; original 1.9 s |
| `vo_tak_powersysst` | tak | Power systems are starting to fluctuate. | radio; m03_airassault; plays by radio; original 2.14 s |
| `vo_tak_wehavemajdam` | tak | We have major damage in aft starboard. | radio; m03_airassault; plays by radio; original 2.24 s |
| `vo_tak_damagelevcrty` | tak | Damage levels are reaching critical. | radio; m03_airassault; plays by radio; original 1.78 s |
| `vo_tak_wecnttakeany` | tak | [alarmed] We can't take any more damage! | radio; m03_airassault; original 1.83 s |
| `vo_tak_damagelev` | tak | Damage levels are holding. | radio; m03_airassault; original 1.43 s |
| `vo_minordamtoseconday` | tak | Minor damage to the secondary hull. | radio; m03_airassault; plays by radio; original 2.04 s |
| `vo_wegotmajordamsec` | tak | We've got major damage to the secondary hull. | radio; m03_airassault; original 2.38 s |
| `vo_tak_wecantakemuch` | tak | We can't take much more fire. | radio; m03_airassault; original 1.62 s |
| `vo_tak_onmorebigshot` | tak | [alarmed] One more big shot and we are done for. | radio; m03_airassault; original 2.12 s |
| `vo_tak_primaryhydarul` | tak | Primary hydraulics system is totally shot. | radio; m03_airassault; original 2.71 s |
| `vo_tak_50clickslz` | tak | 50 clicks from LZ. | radio; m03_airassault; plays by radio; original 1.34 s |
| `vo_tak_30clickslz` | tak | 30 clicks from LZ. | radio; m03_airassault; plays by radio; original 1.4 s |
| `vo_tak_almost10clk` | tak | [shouting] Almost there, 10 clicks! | radio; m03_airassault; plays by radio; original 1.61 s |
| `vo_tak_holyshittri` | tak | [alarmed] Holy shit, the Trianthinide containers are on fire! | radio; m03_airassault; original 2.78 s |
| `vo_tak_suppsysdead` | tak | Suppression system is dead, damnit, nothing! | radio; m03_airassault; original 2.49 s |
| `vo_tak_containhot` | tak | Those containers are still hot, we need to lose the cargo. If the Trianthinide goes up we're all dead! | radio; m03_airassault; original 5.2 s |
| `vo_tak_thatwastoo` | tak | [relieved] That was too close. | radio; m03_airassault; plays by radio; original 1.49 s |
| `vo_tak_dekletmstrg` | tak | Dekard, let me see that Strogg core cannon, I think I can make a quick improvement | human; m04_prison; original 4.32 s |
| `vo_tak_therethatscp` | tak | There, that scope should help with long range targets. | human; m04_prison; original 2.5 s |
| `vo_tak_rdywhnstrs` | tak | Ready when you are Sarge, let's find Strauss. | human; m04_prison, Tak +use; original 2.32 s |
| `vo_tak_thatdtaquite` | tak | That data we found is quite perplexing, just before we landed I found some odd references to something called the Makron Guardian. | human; m04_prison, Tak +use; original 5.78 s |
| `vo_tak_oncewegets` | tak | Once we get Strauss, he'll be able to unlock that data. | human; m04_prison, Tak +use; original 2.56 s |
| `vo_tak_weneedsecproc` | tak | We need to get into that security room to proceed. | human; m04_prison; original 2.33 s |
| `vo_tak_accordacc` | tak | According to this, there should be an access hatch around here somewhere. | human; m04_prison; original 2.98 s |
| `vo_tak_thatalarmb` | tak | That alarm is bound to bring more attention to our position. | human; m04_prison; plays by radio; also spoken face to face, so dry with a radio copy; original 2.52 s |
| `vo_tak_wegottogetg` | tak | We've got to get going, if we lose Strauss' medchip signal, we'll never find him. | radio; m04_prison; plays by radio; original 3.59 s |
| `vo_tak_thatsitdek` | tak | That's it Dekard, the alarms are off and the security doors unlocked. | radio; m04_prison; plays by radio; original 3.04 s |
| `vo_tak_damncutoff` | tak | Damn it, they cut us off. Only way through is to find the override switch in the substructure below us. | human; m04_prison; original 4.88 s |
| `vo_tak_rogethat3` | tak | Roger that. | human; m04_prison; original 0.7 s |
| `vo_tak_bridgereeng` | tak | The Bridge is re-engaging. Good work Darnell | human; m04_prison; original 2.16 s |
| `vo_tak_extractcare` | tak | The extraction teams will take care of these guys | human; m04_prison; original 2.17 s |
| `vo_tak_neg4` | tak | Negative | human; m04_prison; original 0.7 s |
| `vo_tak_foxsq` | tak | Fox squad is close, we've got no choice on this one. | human; m04_prison; original 2.44 s |
| `vo_tak_letmeseewh` | tak | Let me see what I can do. | human; m04_prison; original 1.09 s |
| `vo_tak_okthatconv` | tak | Okay, that's it. The conveyers are disabled. | human; m04_prison; original 2.0 s |
| `vo_tak_weneedtoget` | tak | We need to get through this door | human; m04_prison; original 1.29 s |
| `vo_tak_coverhack` | tak | Cover me, I'll hack this door open | human; m04_prison; original 1.78 s |
| `vo_tak_isobridge` | tak | I've isolated the primary circuit bridge. Won't take long now. | radio; m04_prison; plays by radio; original 2.7 s |
| `vo_tak_firstbr` | tak | First relay is active. Three more. | radio; m04_prison; plays by radio; original 1.88 s |
| `vo_tak_secondact` | tak | Second relay is active. | radio; m04_prison; plays by radio; original 1.37 s |
| `vo_tak_therethird` | tak | There's the third, one more. | radio; m04_prison; plays by radio; original 1.32 s |
| `vo_tak_thatwein` | tak | That's it. We're in. | radio; m04_prison; plays by radio; original 1.14 s |
| `vo_tak_imonit3` | tak | I'm on it | human; m04_prison; original 0.62 s |
| `vo_tak_lookslike` | tak | Looks like we're the first ones here, at least at this entrance. If Darnell and the rest of Anchor squad made it through the locks, they'd be on the far side of the facility by now. | human; m08_cryo; original 7.25 s |
| `vo_tak_opencells` | tak | Opening cells | human; m04_prison; original 0.94 s |
| `vo_tak_allicando` | tak | That's all I can do from here | human; m04_prison; original 1.28 s |
| `vo_tak_soldsold` | tak | [shouting] Soldier, SOLDIER! | human; m04_prison; original 1.26 s |
| `vo_tak_outtolunch` | tak | This guy is out to lunch. | human; m04_prison; original 1.4 s |
| `vo_tak_shit3` | tak | [shouting] Shit! | human; m04_prison; original 0.62 s |
| `vo_tak_strssmedchip` | tak | [worried] Strauss's med-chip signal. It's gone dead. I've lost track of him. | human; m04_prison; original 3.18 s |
| `vo_tak_wehavefindcent` | tak | We have to find the central control room. | human; m04_prison; original 1.58 s |
| `vo_tak_icanfindstrss` | tak | I can find Strauss from there | human; m04_prison; original 1.42 s |
| `vo_tak_centrctrl` | tak | Central control room should be just ahead | human; m04_prison; original 1.88 s |
| `vo_tak_thatmain` | tak | That's the mainframe. | human; m04_prison; original 1.04 s |
| `vo_tak_hangonlord` | tak | [horrified] Hang on. I'm still - Good Lord. What are they doing to those Marines. | human; m04_prison; original 4.37 s |
| `vo_tak_adpsero` | tak | [disgusted] Adrenaline, ADP, Serotonin... We're nothing but fluid factories to them. | human; m04_prison; original 4.27 s |
| `vo_tak_okgetcls` | tak | Okay...I'm getting close... | human; m04_prison; original 1.56 s |
| `vo_tak_ithinkthis` | tak | I think this is it. | human; m04_prison; original 0.98 s |
| `vo_tak_ohshit` | tak | Oh shit. | human; m04_prison; original 1.03 s |
| `vo_tak_itrigalarm` | tak | I triggered an alarm, we are about to have a LOT of company. | human; m04_prison; original 2.65 s |
| `vo_tak_onit` | tak | On it. | human; m04_prison; original 0.35 s |
| `vo_tak_theyrehere` | tak | [shouting] They're here! | human; m04_prison; original 0.79 s |
| `vo_tak_theretoomany` | tak | There are too many of 'em! | human; m04_prison; original 1.11 s |
| `vo_tak_gotmove` | tak | I got him. They're moving him, but he's close! | human; m04_prison; original 2.07 s |
| `vo_tak_notlong` | tak | Not long. | human; m04_prison; original 0.79 s |
| `vo_tak_thistrack` | tak | This is the only place that we can track Strauss from, we need to stay here. | human; m04_prison; original 2.86 s |
| `vo_tak_guidede` | tak | I'll guide you to Strauss Dekard. | human; m04_prison; original 1.4 s |
| `vo_tak_keepmovdek` | tak | Keep moving Dekard, you should come across Strauss soon! | radio; m04_prison; plays by radio; original 2.28 s |
| `vo_tak_directhead` | tak | Directly ahead Dekard, Strauss is right in front of you. | radio; m04_prison; plays by radio; original 2.3 s |
| `vo_tak_hangmom` | tak | [worried] Hang on a moment... It's a transport system, looks like it's taking him down into... Damn. Bio-processing | radio; m04_prison; plays by radio; original 5.96 s |
| `vo_tak_actlift` | tak | I've activated the lift, Dekard. It'll take you straight to the bio-processing level. You better hurry though, doesn't look like Strauss has much time left. | radio; m04_prison; plays by radio; original 6.68 s |
| `vo_tak_pris_door1` | tak | Let me get this door open. | human; m04_prison; original 1.35 s |
| `vo_tak_pris_door2` | tak | Opening this door | human; m04_prison; original 0.92 s |
| `vo_tak_pris_door3` | tak | Accessing the door panel | human; m04_prison; original 1.25 s |
| `vo_tak_pris_door4` | tak | One second for this door | human; m04_prison; original 1.31 s |
| `vo_tak_pris_door5` | tak | Opening the door | human; m04_prison; original 0.96 s |
| `vo_tak_pris_door6` | tak | I'll open this door | human; m04_prison; original 0.91 s |
| `vo_tak_gotalok` | tak | I've got a lock on Strauss. | radio; m05_bio; original 1.21 s |
| `vo_tak_keepmvcls` | tak | Keep moving, Dekard. You're getting closer. | radio; m05_bio; original 1.58 s |
| `vo_tak_straightah` | tak | Straight ahead, Dekard. | radio; m05_bio; original 1.01 s |
| `vo_tak_chkright` | tak | Check the right. | radio; m05_bio; original 0.72 s |
| `vo_tak_hetoleft` | tak | He's to the left. | radio; m05_bio; original 0.92 s |
| `vo_tak_closingin` | tak | You're closing in on him, Dekard. | radio; m05_bio; original 1.23 s |
| `vo_tak_straussdsnt` | tak | Strauss doesn't have much time. | radio; m05_bio; original 1.58 s |
| `vo_tak_watchdek` | tak | [worried] You're almost there, Dekard. But I'm seeing some unusual activity on the Strogg network, the process Strauss is going to go through doesn't look good. Watch yourself, Dekard, we have no idea what's down there. | radio; m05_bio; plays by radio; original 9.05 s |
| `vo_tak_dekstrss` | tak | Dekard. Strauss should be just ahead. | radio; m05_bio; plays by radio; original 1.7 s |
| `vo_tak_holdtgt` | tak | Hold tight, Dekard. We're on our way. | radio; m05_bio; plays by radio; original 1.68 s |
| `vo_tak_wontmuch` | tak | It won't be much longer, Dekard. | radio; m05_bio; plays by radio; original 1.21 s |
| `vo_tak_evacdek` | tak | We just called for an Evac, Dekard. The dropship's inbound. Just hold on. | radio; m05_bio; plays by radio; original 3.56 s |
| `vo_tak_wecntget` | tak | We can't get into the chamber you are in, something is keeping us out! | radio; m05_bio; plays by radio; original 2.76 s |
| `vo_tak_almostshit` | tak | Almost there. We - Shit, they patched the security bypass. We'll be there as soon as we can, Dekard. | radio; m05_bio; plays by radio; original 6.52 s |
| `vo_tak_yessir6` | tak | Yes sir. | human; m05_bio; original 0.64 s |
| `vo_tak_moving5` | tak | Moving. | radio; m05_bio; plays by radio; original 0.54 s |
| `vo_tak_rogmoveup` | tak | Roger, moving up. | radio; m05_bio; plays by radio; original 0.99 s |
| `vo_tak_downmin` | tak | I'll have this down in a minute | human; m05_bio; original 1.25 s |
| `vo_tak_really2` | tak | [surprised] Really? | human; m05_bio; original 0.77 s |
| `vo_tak_damnfast` | tak | [delighted] Damn, that is faster! Wow. Thanks. | human; m05_bio; original 2.91 s |
| `vo_tak_givsec` | tak | Give it a second. | human; m05_bio; original 0.72 s |
| `vo_tak_strssdecrypt` | tak | Now that we have Strauss, he should be able to decrypt the Strogg data. | human; m05_bio, Tak +use; original 2.91 s |
| `vo_tak_wefndunprot` | tak | We found an unprotected Nexus access terminal earlier today, downloaded an enormous amount of encrypted Strogg data- data nobody in Sci-tech has ever seen before. | human; m05_bio; original 8.13 s |
| `vo_tak_docreat` | tak | Strauss, do you know what that thing was planning on doing to you? | human; m05_bio; original 2.78 s |
| `vo_tak_dekinsci` | tak | Dekard, I need you in Sci-tech | radio; m06_mcc; original 1.63 s |
| `vo_tak_heydekwhenyou` | tak | Hey Dekard, when you get a chance, stop by Sci-tech | radio; m06_mcc; original 2.21 s |
| `vo_tak_dekyougoing` | tak | Dekard, you're going to want to see the data we've uncovered here in Sci-tech | radio; m06_mcc; original 3.04 s |
| `vo_tak_dekwepouringover` | tak | [serious] Dekard, we've been pouring over the data since Strauss provided the decryption algorithms, and we've come across something really disturbing... | human; m06_mcc; original 5.53 s |
| `vo_tak_numrefvalk` | tak | [serious] There are a number of references to the Makron, or Makrons, we aren't sure, but more importantly, there is talk of some kind of Makron Guardian, the Strogg refer to it as the Valkaryne. | human; m06_mcc; original 8.94 s |
| `vo_tak_wemins` | tak | We're minutes away from fully decoding this sequence, once that is complete we will... | human; m06_mcc; original 3.55 s |
| `vo_tak_whathellgo` | tak | [alarmed] What the hell is going on?! | human; m06_mcc; original 1.25 s |
| `vo_tak_dekperi` | tak | Dekard, get to a perimeter defense gun! | human; m06_mcc, Tak +use; original 1.72 s |
| `vo_tak_ineedtostay` | tak | I need to stay here and get this data decoded! | human; m06_mcc, Tak +use; original 1.86 s |
| `vo_tak_sorrydekn` | tak | Sorry Dekard, I need to focus on this data! | human; m06_mcc, Tak +use; original 2.35 s |
| `vo_tak_wefindec` | tak | We finished decoding the data about the Makron guardian, a.k.a. the Valkaryne? She is the reason why another Makron appeared so quickly after the first one fell. Her entire purpose is to awaken a new Makron when one is destroyed. | human; m06_mcc; original 11.15 s |
| `vo_tak_valkact` | tak | The Valkaryne acts as a data conduit for a newly awakened Makron. She filters all the data from the Nexus into a new Makron, making sure the Strogg leadership doesn't skip a beat. This is even more concerning- since she can filter Nexus information directly, it's possible she doesn't need the Nexus like the other Strogg do. She can function without it! | human; m06_mcc; original 17.74 s |
| `vo_tak_datapoint` | tak | The data we found pointed us to a cryogenic facility where perhaps hundreds of Makrons are stored in stasis, if the Nexus assault is successful - the Valkaryne will just awaken another Makron immediately and we'll be back to square one. | human; m06_mcc; original 10.91 s |
| `vo_tak_unfortstrgg` | tak | Unfortunately, the Strogg have already begun to shut down access lines to the Cryogenics facility, like a preemptive action in case they detect that the Makron is danger. Locking mechanisms are shutting down as we speak. | human; m06_mcc; original 10.26 s |
| `vo_tak_hundredsmak` | tak | [grim] Hundreds of Makrons...We've got to succeed | human; m06_mcc, Tak +use; original 2.32 s |
| `vo_tak_letsgodek` | tak | Let's go Dekard. | human; m06_mcc, Tak +use; original 0.98 s |
| `vo_tak_routtocryo` | tak | The route to the Cryogenics facility is closing as we speak, we have to go! | human; m06_mcc, Tak +use; original 3.27 s |
| `vo_tak_srggetmv` | tak | Sarge, we gotta get moving! The Hannibal's about to blow | radio; m07_race; plays by radio; original 2.46 s |
| `vo_tak_holyshit` | tak | [shocked] Holy shit! The hannibal is gone! | radio; m07_race; plays by radio; original 2.0 s |
| `vo_tak_lockclose` | tak | Dekard, the locks are closing, you've got to haul ass! | radio; m07_race; original 2.44 s |
| `vo_tak_getmvdek` | tak | [shouting] Get moving Dekard! | radio; m07_race; original 1.02 s |
| `vo_tak_youthnklt` | tak | [worried] You think the LT was onboard? | radio; m07_race; plays by radio; original 1.47 s |
| `vo_tak_dekwatchout` | tak | Dekard, watch out ahead, there's a pit you'll need to boost over or go around! | radio; m07_race; plays by radio; original 3.55 s |
| `vo_tak_useboost` | tak | [shouting] Use your boost! | radio; m07_race; plays by radio; original 0.98 s |
| `vo_tak_boosting` | tak | [shouting] Boosting! | radio; m07_race; plays by radio; original 0.69 s |
| `vo_tak_wedefrt` | tak | We're definitely in the right place. I'm picking up all kinds of EM and data traffic. Navajas, you think you can blast through this ice wall? | human; m08_cryo; original 5.73 s |
| `vo_tak_heysrg` | tak | [curious] Hmm. Hey, Sarge. Look at this. I don't think this is pure ice... It's got to be a suspended polymer of some kind. I bet that Strogg Napalm launcher would punch a hole right through it. | human; m08_cryo; original 9.02 s |
| `vo_tak_hmmsrgna` | tak | Hmm. Hey, Sarge. Your Strogg Napalm launcher should punch a hole right through it. | human; m08_cryo; original 3.9 s |
| `vo_tak_weneveloc` | tak | We never located any information about what the Valkaryne actually looks like, we need to stay on our toes. | human; m08_cryo, Tak +use; original 4.74 s |
| `vo_tak_onceval` | tak | Once we take care of the Valkaryne, we'll need to destroy the cryogenically frozen Makrons next. | human; m08_cryo, Tak +use; original 4.41 s |
| `vo_tak_lockload` | tak | Locked and loaded, Sarge. | human; m08_cryo, Tak +use; original 1.16 s |
| `vo_tak_onesecthr` | tak | One second... there... | human; m08_cryo; original 1.6 s |
| `vo_tak_wowlkplc` | tak | [in awe] Wow...look at this place | human; m08_cryo; original 1.65 s |
| `vo_tak_maynotknw` | tak | I may not know as much about the Strogg as Strauss, but from the looks of these supports, we're at the bottom of the facility... Or damn close to it. The main entrance has to be close. | human; m08_cryo; original 8.13 s |
| `vo_tak_darncomemrk` | tak | Darnell, come in...Markswell, this is Falcon squad, can anybody read me? | human; m08_cryo; original 3.55 s |
| `vo_tak_lookslikecomm` | tak | Looks like communications are going to be a bit dodgy down here. | human; m08_cryo; original 2.37 s |
| `vo_tak_lookathis` | tak | [in awe] Look at this! The Strogg may be crude, but their energy efficiency is staggering. There's enough liquid cryocene pumping through here to freeze a city. | human; m08_cryo; original 7.6 s |
| `vo_tak_goodquest` | tak | Good question.. | human; m08_cryo; original 0.98 s |
| `vo_tak_iwonder` | tak | [curious] I wonder how they maintain the temperature differential without compensating for the atmospheric pressure? | human; m08_cryo; original 4.16 s |
| `vo_tak_yourealize` | tak | [in awe] You realize we're the first human eyes to ever see the inside of this facility? | human; m08_cryo; original 3.42 s |
| `vo_tak_usecoredis` | tak | Dekard, use your core cannon to dislodge those stalactites! | human; m08_cryo; original 3.01 s |
| `vo_tak_darnell` | tak | [shouting] Darnell! | human; m08_cryo; original 0.81 s |
| `vo_tak_evdwn` | tak | [shouting] Everybody down! | human; m08_cryo; original 1.15 s |
| `vo_tak_itcryocfrz` | tak | [panicked] It's cryocene. They're gonna freeze us alive. | human; m08_cryo; original 2.18 s |
| `vo_tak_ddcc` | tak | [panicked] Darnell! Darnell! Come in, Come in! | human; m08_cryo; original 1.74 s |
| `vo_tak_itmakguard` | tak | [shouting] It's the Makron Guardian, The Valkaryne! Darnell, fall back! Fall back! | human; m08_cryo; original 3.95 s |
| `vo_tak_darngethell` | tak | [shouting] Darnell, get the hell outta there! | human; m08_cryo; original 1.49 s |
| `vo_tak_sheflood` | tak | [panicked] She's flooded the room with cryocene! | human; m08_cryo; original 1.67 s |
| `vo_tak_wecantlast` | tak | [strained] Dekard, we can't last much longer! | human; m08_cryo; original 1.86 s |
| `vo_tak_cantfeelhand` | tak | [terrified] I can't feel my hands! | human; m08_cryo; original 1.58 s |
| `vo_tak_wowcls` | tak | [relieved] Wow, that was close. | human; m08_cryo; original 1.51 s |
| `vo_tak_darnman` | tak | [sad] Good soldier? Darnell was a good man. Falcon Squad won't be the same without him. | human; m08_cryo; original 4.08 s |
| `vo_tak_sargehrvalk` | tak | [shouting] Sarge, it's here. The Valkaryne! | human; m08_cryo; original 1.82 s |
| `vo_tak_readingsorts` | tak | [alarmed] I'm reading all sorts of data traffic. Sarge... The Makron is coming online! | human; m08_cryo; original 3.81 s |
| `vo_tak_everover` | tak | [shouting] Everybody, over here! Look! | human; m08_cryo; original 1.53 s |
| `vo_tak_die` | tak | [screams in agony] Arrrghh! | human; m08_cryo; original 0.94 s |

#### Awakening Markswell re-voiced (215 clips, 14102 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `vo_marks_ateastman` | markswell | At ease. The man standing beside me is Sergeant Dekard Chase. Shortly before our deployment from the Patton, he was transferred to this squad. Darnell and I served with him on Earth - best non-com in the outfit as far as I'm concerned. I'll be coordinating operations through him from now on. | human; m01_stranarus_trench; original 16.16 s |
| `vo_marks_thatsusgent` | markswell | That's us gentlemen, briefing will continue in the air, let's get this show on the road! | human; m01_stranarus_trench; original 3.95 s |
| `vo_marks_falconsqsd` | markswell | [shouting] Falcon Squad, saddle up! | human; m01_stranarus_trench; original 1.81 s |
| `vo_marks_oklisten` | markswell | Okay, listen up! We've been ordered in with Atlas walker squad and Hades infantry unit to hit one of the Strogg's oldest raw materials processing facilities. Our objective is to gather data from the facility, while Hades and Atlas prep to destroy it. This facility is heavily guarded. | human; m01_stranarus_trench; original 14.33 s |
| `vo_marks_evholdvans` | markswell | [shouting] Everybody hold on! Vansen, we lost two marines and the starboard hull is compromised. | human; m01_stranarus_trench; original 4.18 s |
| `vo_marks_understdt` | markswell | Understood. Tak, prepare a step-out line, we're taking the hard way out. | human; m01_stranarus_trench; original 3.71 s |
| `vo_marks_everbdyup` | markswell | [shouting] Everybody up! Grab your gear! | human; m01_stranarus_trench; original 1.77 s |
| `vo_marks_takcutem` | markswell | Tak, cut them out of there! | human; m01_stranarus_trench; original 1.44 s |
| `vo_marks_hrdlady` | markswell | You heard the lady, move! Go Go Go! Hit the ground and get moving! | human; m01_stranarus_trench; original 3.67 s |
| `vo_marks_darndektakg` | markswell | Darnell, Dekard, Tak, get the hell up here. We're pinned down! | radio; m01_stranarus_trench; original 3.02 s |
| `vo_marks_ddtgetup` | markswell | Dekard, Darnell, get Tak up here, we need a tech here immediately! | radio; m01_stranarus_trench; original 3.39 s |
| `vo_marks_marineswher` | markswell | Marines, where are you?! Regroup at my position! | radio; m01_stranarus_trench; original 2.51 s |
| `vo_marks_whatsholdup` | markswell | What's the hold up marines!? | radio; m01_stranarus_trench; original 1.26 s |
| `vo_marks_dekoverhr` | markswell | [shouting] Dekard, over here! | human; m01_stranarus_trench; original 1.58 s |
| `vo_marks_twowalkfl` | markswell | Two walkers tried to flank the turrets through the supply tunnels, but they were ambushed. The walkers are intact, but damaged. Dekard, Navajas, Tak breach those tunnels and repair those Walkers. It's the only way we're gonna get past these turrets. | human; m01_stranarus_trench; original 11.28 s |
| `vo_marks_twowalkfl_alt` | markswell | Walkers tried to flank the turrets through the supply tunnels, but they were ambushed. One walker is left and intact, but damaged. Dekard, Navajas, Tak breach those tunnels and repair that Walker. It's the only way we're gonna get past these turrets. | human; m01_stranarus_trench; original 12.26 s |
| `vo_marks_forwent` | markswell | The forward entrance to the facility is too heavily defended, we can't get any closer. | human; m01_stranarus_trench, Markswell +use; original 3.79 s |
| `vo_marks_getmov` | markswell | [shouting] Get moving marine! | human; m01_stranarus_trench, Markswell +use; original 1.26 s |
| `vo_marks_deknottell` | markswell | [stern] Dekard, I'm not going to tell you again. | human; m01_stranarus_trench, Markswell +use; original 1.79 s |
| `vo_marks_rogertht2` | markswell | Roger that. | radio; m01_stranarus_trench; plays by radio; original 0.88 s |
| `vo_marks_underhvyfr` | markswell | [urgent] We're under heavy fire. We need assistance, how close are you? | radio; m01_stranarus_trench; plays by radio; original 2.98 s |
| `vo_marks_geitfin` | markswell | Get it finished and get back here! | radio; m01_stranarus_trench; plays by radio; original 1.67 s |
| `vo_marks_rogdbl` | markswell | Roger, double time it Navajas. | radio; m01_stranarus_trench; original 1.78 s |
| `vo_marks_dektkoutturr` | markswell | [shouting] Dekard, take out those turrets! | radio; m01_stranarus_trench; plays by radio; original 1.64 s |
| `vo_marks_dektaktake` | markswell | Dekard, Tak, take out those turrets! | radio; m01_stranarus_trench; original 1.98 s |
| `vo_marks_rogthat2` | markswell | Roger that. | radio; m01_stranarus_trench; plays by radio; original 0.88 s |
| `vo_marks_okmarup` | markswell | [shouting] Okay marines, up and over! | radio; m01_stranarus_trench; plays by radio; original 1.59 s |
| `vo_marks_goodjbtakdek` | markswell | Good job Tak, Dekard. | human; m01_stranarus_trench; original 1.68 s |
| `vo_marks_goodjobdek` | markswell | [shouting] Good job Dekard! | human; m01_stranarus_trench; original 1.18 s |
| `vo_marks_allableatlas` | markswell | All able bodied Atlas and Hades squad members have moved into the facility via the tunnels your team cleared. Dekard, Tak, Navajas, you're with me. Darnell, stay behind and cover Mitchell until the wounded are stabilized. | human; m01_stranarus_trench; original 11.66 s |
| `vo_marks_onmemove` | markswell | [shouting] On me, Move out! | human; m01_stranarus_trench; original 1.44 s |
| `vo_marks_moveout2` | markswell | [shouting] Move out! | human; m01_stranarus_trench; original 0.91 s |
| `vo_mark_tre_getout` | markswell | Dekard, get out of that walker! | radio; m01_stranarus_trench; plays by radio; original 1.58 s |
| `vo_mark_tre_fallin` | markswell | Dekard, fall in. | human; m01_stranarus_trench; original 1.16 s |
| `vo_marks_hadesatlas` | markswell | [wry] Hades and Atlas are prepping this facility for some fireworks, let's get in, get our data, and get out. | human; m02_trian; original 5.02 s |
| `vo_marks_letsmove2` | markswell | Let's move. | human; m02_trian; original 0.8 s |
| `vo_marks_keepittight` | markswell | Keep it tight people. | human; m02_trian; original 1.22 s |
| `vo_marks_idlikeemp` | markswell | I'd sure like to know how the EMP convoys are proceeding. | human; m02_trian, Markswell +use; original 2.84 s |
| `vo_marks_iknowfirstdek` | markswell | [reassuring] I know it's your first command, Dekard. Don't worry, you're the right man for the job. | human; m02_trian, Markswell +use; original 3.67 s |
| `vo_marks_dekstayfoc` | markswell | [stern] Dekard, stay focused. We've got a job to do. | human; m02_trian, Markswell +use; original 2.28 s |
| `vo_marks_apparentnot` | markswell | Apparently not, let's double time it, they're directly ahead. | human; m02_trian; original 2.88 s |
| `vo_marks_wereadrazor` | markswell | We read you Razor 16, Falcon is on the way. | human; m02_trian; original 2.56 s |
| `vo_marks_howmaysurv` | markswell | How many Razor survivors are there? | human; m02_trian; original 1.55 s |
| `vo_marks_nowordnoth` | markswell | No word, nothing yet. | human; m02_trian; original 1.44 s |
| `vo_marks_hereplannav` | markswell | Here's the plan: Navajas, stay here and hold this position with Garrett. The rest of us will push ahead to the generators and shut them down. | human; m02_trian; original 6.66 s |
| `vo_marks_letsgo3` | markswell | Let's go. | human; m02_trian; original 0.88 s |
| `vo_marks_rogerthtterm` | markswell | Roger that Darnell, try to locate a terminal that Tak can use to data mine. | human; m02_trian; original 3.63 s |
| `vo_marks_shootrepbot` | markswell | [shouting] Shoot the repair bots marines! | human; m02_trian; original 1.84 s |
| `vo_marks_tkoutrep` | markswell | [shouting] Take out those repair bots! | human; m02_trian; original 1.6 s |
| `vo_marks_takeout2` | markswell | [shouting] Take that thing out! | human; m02_trian; original 1.21 s |
| `vo_marks_takctrlstat` | markswell | Tak, get on this control station and keep that overload going. | human; m02_trian; original 2.79 s |
| `vo_marks_standdarn` | markswell | Standby Darnell. | human; m02_trian; original 1.38 s |
| `vo_marks_alsplitting` | markswell | Alright, we're splitting up, Dekard, Tak, locate Darnell and Mitchell, see if the terminal they located will work for data mining. I'm going back with Navajas to help Razor complete their objective. | human; m02_trian; original 8.97 s |
| `vo_marks_darnloctermd` | markswell | Darnell, Tak and Dekard are coming your way. | human; m02_trian; original 2.3 s |
| `vo_marks_headback` | markswell | I'm heading back. Get moving you two. | human; m02_trian; original 1.93 s |
| `vo_marks_youheardm` | markswell | You heard the man, get moving! | human; m02_trian, Markswell +use; original 1.54 s |
| `vo_marks_deknownot` | markswell | [stern] Dekard, now is not the time. | human; m02_trian, Markswell +use; original 1.72 s |
| `vo_marks_youhaveords` | markswell | [shouting] You have your orders marine! | human; m02_trian, Markswell +use; original 1.61 s |
| `vo_marks_rogetakst` | markswell | Roger that Tak, standby. | radio; m02_trian; plays by radio; original 1.71 s |
| `vo_marks_okfalcgoc` | markswell | Okay Falcon, GOC has changed our primary objective. We are to locate that unsecured Nexus access point at all costs, download any critical data we can, and get it back to the brass pronto. | radio; m02_trian; plays by radio; original 10.46 s |
| `vo_makrs_dekyouandyour` | markswell | Dekard, you and your team follow Tak to that access point, we'll catch up ASAP. | radio; m02_trian; plays by radio; original 3.63 s |
| `vo_marks_rogmakeitfast` | markswell | Roger that, make it fast, we have a gunship heading our way for evac. Atlas and Hades squads are ready to scrub this facility, you're on a timeline marines | radio; m02_trian; plays by radio; original 7.85 s |
| `vo_marks_okgents` | markswell | Okay gentlemen, let's get moving to the LZ. Atlas and Hades squads are about to nuke this facility off the map, we don't want to be around for it. | human; m02_trian; original 6.86 s |
| `vo_marks_rogfalc1` | markswell | Roger Falcon 1, we are inbound to LZ | radio; m02_trian; plays by radio; original 2.37 s |
| `vo_marks_didyouget` | markswell | Did you get the data Tak? | human; m02_trian; original 1.37 s |
| `vo_marks_everybodyonb` | markswell | [shouting] Everybody onboard! | human; m02_trian; original 1.4 s |
| `vo_marks_goodbadworse` | markswell | [dry] Good news, bad news, and worse news gentlemen. | human; m03_airassault; original 2.36 s |
| `vo_marks_goodfirst` | markswell | Good news first, despite our losses, our mission to the Trianthinide facility was a success. The facility was successfully destroyed and the data that we collected has perked the interests of SMC top brass. | human; m03_airassault; original 10.84 s |
| `vo_marks_worsenews` | markswell | [grim] Worse news, we just got word from the Hannibal, all four operation advantage EMP convoys were wiped out. Most of the ground forces are captured or dead, and it would seem that the Strogg have replaced their leader with a new Makron. | human; m03_airassault; original 11.26 s |
| `vo_marks_empeffortf` | markswell | That's right, after the EMP effort failed, Sci-Tech turned to the data we collected and discovered fragments pointing to how the Strogg brought a new Makron online so quickly. Unfortunately the rest of the data is heavily encrypted; and since it was our find, we've been tasked with locating the only marine that can unlock the rest of this critical data. | human; m03_airassault; original 16.67 s |
| `vo_marks_yeshannib` | markswell | Yes, the Hannibal has determined that Strauss is alive and en route to a Strogg bio processing center. | human; m03_airassault; original 4.83 s |
| `vo_marks_nowbadnews` | markswell | [grim] Now the bad news, we aren't heading back to the MCC. We've changed course to join up with a multiple unit task force to infiltrate the Strogg medlabs, prisons, and bio processing centers. | human; m03_airassault; original 9.47 s |
| `vo_marks_theirgoal` | markswell | Their goal, to locate pre-stroggified marines. Our goal, to locate and rescue Strauss. | human; m03_airassault; original 5.35 s |
| `vo_marks_iknowshort` | markswell | [solemn] Marines, I know we're short-handed, but stay frosty- getting this data decrypted could change the tide of this war in Earth's favor. Dekard, Darnell, I don't have to tell you what's at stake here, you've seen what the Strogg did to Earth firsthand.. | human; m03_airassault; original 12.41 s |
| `vo_marks_everystation` | markswell | [shouting] Everybody to stations! Go! | human; m03_airassault; original 1.78 s |
| `vo_marks_dekgbelly` | markswell | Dekard, get to the belly turret! | radio; m03_airassault; plays by radio; original 1.44 s |
| `vo_marks_dekmanbell` | markswell | Dekard, man that belly turret now! | radio; m03_airassault; plays by radio; original 2.0 s |
| `vo_makrs_movedek1` | markswell | [shouting] Move Dekard! | radio; m03_airassault; plays by radio; original 1.02 s |
| `vo_marks_okstations` | markswell | Okay, stations check. | radio; m03_airassault; plays by radio; original 1.46 s |
| `vo_marks_mitchremain` | markswell | Mitchell, remain seated at all times, keep an eye on our guest and stay out of harm's way. | radio; m03_airassault; plays by radio; original 4.29 s |
| `vo_marks_dekfloat` | markswell | Dekard, you're on floating duty - stay on your toes. | radio; m03_airassault; plays by radio; original 2.77 s |
| `vo_marks_takwherearewe` | markswell | Tak, where are we? | radio; m03_airassault; plays by radio; original 1.38 s |
| `vo_marks_thirdwingf1` | markswell | Third wing, this is Falcon 1, status, over. | radio; m03_airassault; original 2.75 s |
| `vo_marks_hangon` | markswell | [shouting] Hold on! | radio; m03_airassault; plays by radio; original 1.13 s |
| `vo_marks_dektakedest` | markswell | Dekard, take out that destroyer on our tail! | radio; m03_airassault; plays by radio; original 2.08 s |
| `vo_marks_dekfightt` | markswell | Dekard, that fighter on our tail is ripping us apart, take it out! | radio; m03_airassault; plays by radio; original 2.8 s |
| `vo_marks_takeoutt6` | markswell | Dekard, take out that target on our 6! | radio; m03_airassault; plays by radio; original 2.02 s |
| `vo_marks_takhitsupp` | markswell | Tak, hit the fire suppression system! | radio; m03_airassault; plays by radio; original 1.78 s |
| `vo_marks_taktact` | markswell | Tak, get back to tactical. Dekard, grab that Strogg cold cannon and put out those fires! | radio; m03_airassault; plays by radio; original 4.4 s |
| `vo_mairs_dekshutturr` | markswell | Dekard, I'm shutting down your turret, put out that fire! | radio; m03_airassault; original 2.4 s |
| `vo_marks_gunnersfire` | markswell | [shouting] Gunners, fire at will! | radio; m03_airassault; original 1.49 s |
| `vo_marks_darndekfirew` | markswell | [shouting] Darnell, Dekard, fire at will! | radio; m03_airassault; original 2.01 s |
| `vo_marks_dekusemiss` | markswell | [shouting] Dekard, use your guided missiles! | radio; m03_airassault; original 2.08 s |
| `vo_marks_eagle23fire` | markswell | Eagle 23, I see an engine fire, confirm? | radio; m03_airassault; original 2.48 s |
| `vo_marks_23isgone` | markswell | Eagle 23 is gone. | radio; m03_airassault; plays by radio; original 1.8 s |
| `vo_marks_eagle15hit` | markswell | Eagle 15 is hit. | radio; m03_airassault; plays by radio; original 1.51 s |
| `vo_marks_eagle15dest` | markswell | Eagle 15 destroyed. | radio; m03_airassault; plays by radio; original 1.88 s |
| `vo_markswell_raven8com` | markswell | [shouting] Raven 8, come in! | radio; m03_airassault; plays by radio; original 1.11 s |
| `vo_makrs_exploraven8` | markswell | Explosion on Raven 8, going down hard! | radio; m03_airassault; plays by radio; original 2.84 s |
| `vo_marks_dekgetbackpos` | markswell | Dekard! Get back to your position, we're getting hammered! | radio; m03_airassault; original 2.69 s |
| `vo_marks_dekweneedyouin` | markswell | Dekard, we need you in position! | radio; m03_airassault; original 1.84 s |
| `vo_makrs_getbackpost` | markswell | Get back to your post, Marine! | radio; m03_airassault; original 2.01 s |
| `vo_marks_stopfriend` | markswell | [shouting] Dekard, stop shooting friendlies! | radio; m03_airassault; original 1.94 s |
| `vo_marks_thoseourship` | markswell | Those are our ships, stop shooting! | radio; m03_airassault; original 1.97 s |
| `vo_marks_dekdonotdam` | markswell | Dekard, do not damage friendly craft! | radio; m03_airassault; original 2.36 s |
| `vo_marks_dekwatchfire` | markswell | [shouting] Dekard, watch your fire! | radio; m03_airassault; original 1.55 s |
| `vo_marks_takwhatpos` | markswell | Tak, what's our position? | radio; m03_airassault; original 1.4 s |
| `vo_marks_taktellcls` | markswell | Tak, tell me we're getting close! | radio; m03_airassault; original 1.75 s |
| `vo_marks_dekwelldone` | markswell | [shouting] Dekard, well done! | radio; m03_airassault; original 1.5 s |
| `vo_marks_goodshotdek` | markswell | [shouting] Good shot Dekard! | radio; m03_airassault; original 1.43 s |
| `vo_marks_niceshootgun` | markswell | [shouting] Nice shooting gunners! | radio; m03_airassault; original 1.48 s |
| `vo_marks_niceshotdek` | markswell | [shouting] Nice shot Dekard! | radio; m03_airassault; original 1.48 s |
| `vo_marks_dekgetofire` | markswell | Dekard, get to fire control and suppress that fire! | radio; m03_airassault; plays by radio; original 2.89 s |
| `vo_marks_dekfirectrln` | markswell | Dekard, get to fire control NOW. | radio; m03_airassault; plays by radio; original 2.05 s |
| `vo_marks_goodbackbell` | markswell | Good job Dekard, now get back to the belly turret. | radio; m03_airassault; plays by radio; original 2.57 s |
| `vo_marks_takhitfire` | markswell | Tak, hit the fire suppression system! | radio; m03_airassault; original 2.09 s |
| `vo_marks_takgettac` | markswell | Tak, get back to tactical. Dekard, grab that Strogg cold cannon and put out that cargo! | radio; m03_airassault; original 4.31 s |
| `vo_marks_darnmovetobelly` | markswell | Darnell, move to the belly turret, we have heavy incoming from below. | radio; m03_airassault; original 3.38 s |
| `vo_marks_dekextingcarg` | markswell | [shouting] Dekard, extinguish that cargo NOW! | radio; m03_airassault; original 2.29 s |
| `vo_marks_goodjbdek` | markswell | Good job Dekard. | radio; m03_airassault; original 1.26 s |
| `vo_marks_dekgettoeject` | markswell | Dekard, get to the cargo controls and eject the cargo. | radio; m03_airassault; original 2.8 s |
| `vo_marks_dekejectvol` | markswell | [shouting] Dekard, eject the volatile cargo! | radio; m03_airassault; original 2.31 s |
| `vo_marks_getcrgo` | markswell | Get that cargo off this ship marine! | radio; m03_airassault; original 2.19 s |
| `vo_marks_dekgettotop` | markswell | Dekard, get to the topside turret. | radio; m03_airassault; plays by radio; original 2.15 s |
| `vo_marks_dektopturr` | markswell | Dekard, man the topside turret now! | radio; m03_airassault; plays by radio; original 2.38 s |
| `vo_marks_movedektopturr` | markswell | [shouting] Move Dekard, topside turret ASAP! | radio; m03_airassault; plays by radio; original 3.03 s |
| `vo_marks_dekhelpnavfe` | markswell | Dekard, help Navajas get those feeders operational! | radio; m03_airassault; plays by radio; original 2.71 s |
| `vo_marks_getfeednow` | markswell | [shouting] Get those feeders operational NOW! | radio; m03_airassault; plays by radio; original 2.01 s |
| `vo_marks_dekmovetopt` | markswell | Dekard, back to the topside turret. | radio; m03_airassault; plays by radio; original 2.03 s |
| `vo_marks_movedek2` | markswell | [shouting] Move Dekard! | radio; m03_airassault; plays by radio; original 1.25 s |
| `vo_marks_dekgettosec` | markswell | Dekard, get to the secondary engine panel and reset the port engine! | radio; m03_airassault; plays by radio; original 3.28 s |
| `vo_marks_dekgetengin` | markswell | Dekard, get to the engine reset panel NOW! | radio; m03_airassault; plays by radio; original 2.59 s |
| `vo_marks_dekprsseng` | markswell | Dekard, press engage on that engine panel! | radio; m03_airassault; plays by radio; original 2.26 s |
| `vo_marks_deknow` | markswell | [shouting] Dekard, now! | radio; m03_airassault; plays by radio; original 1.31 s |
| `vo_marks_grtworkdek` | markswell | Great work Dekard. | radio; m03_airassault; plays by radio; original 1.46 s |
| `vo_marks_everyprep` | markswell | Everybody prep for landing, back to your seats. | radio; m03_airassault; plays by radio; original 2.4 s |
| `vo_marks_everybdyback` | markswell | Everybody back to your seats. | radio; m03_airassault; plays by radio; original 1.63 s |
| `vo_marks_everybdyout` | markswell | [shouting] Everybody out! Double time! | human; m03_airassault; original 1.68 s |
| `vo_marks_infiltopsid` | markswell | Dekard. You, Tak, and Darnell infiltrate topside. See if you can gain access to the facility specs, it's the only way we're gonna find Strauss in time. Navajas, Mitchell, and I have been ordered to meet up with the other extraction teams. We'll coordinate as soon as you locate the specs. | human; m03_airassault; original 13.47 s |
| `vo_marks_moveout3` | markswell | [shouting] Move out! | human; m03_airassault; original 0.77 s |
| `vo_marks_dekstatus` | markswell | Dekard, Darnell what's your status, we lost radio contact for a while | radio; m04_prison; plays by radio; original 3.12 s |
| `vo_marks_wealmost` | markswell | Roger that. Hold tight, we're almost there. | radio; m04_prison; plays by radio; original 2.0 s |
| `vo_marks_mitchwipe` | markswell | Mitchell, Navajas, wipe out those squibs and secure those doors! | human; m04_prison; original 3.19 s |
| `vo_marks_takgetcompu` | markswell | Tak, get back on that computer, find Strauss! | human; m04_prison; original 2.48 s |
| `vo_marks_dekholdpos` | markswell | Dekard. We need to hold this position, you get to Strauss. | human; m04_prison; original 2.41 s |
| `vo_marks_takeupdef` | markswell | Darnell, Navajas, Mitchell, take up defensive positions | human; m04_prison; original 2.51 s |
| `vo_marks_mitchturr` | markswell | Mitchell get on that Turret | human; m04_prison; original 1.23 s |
| `vo_marks_dekgetgoing` | markswell | [shouting] Dekard, get going! | human; m04_prison; original 0.91 s |
| `vo_marks_getnow` | markswell | [shouting] Get moving Dekard, now! | human; m04_prison, Markswell +use; original 1.44 s |
| `vo_marks_areyouhard` | markswell | [exasperated] Are you hard of hearing marine, get to Strauss! | human; m04_prison, Markswell +use; original 2.19 s |
| `vo_marks_holdposition` | markswell | Dekard, we can't hold this position forever, go! | human; m04_prison, Markswell +use; original 2.37 s |
| `vo_marks_pris_lgun` | markswell | Dekard, before you go, we found this Strogg lightning gun, you might need it | human; m04_prison; original 3.44 s |
| `vo_marks_dekstatrep` | markswell | Dekard, status report. | radio; m05_bio; plays by radio; original 1.14 s |
| `vo_marks_shitstrss` | markswell | [concerned] Shit. What about Strauss, what's his condition? | radio; m05_bio; plays by radio; original 2.48 s |
| `vo_marks_niceevac` | markswell | Nice work, Falcon. Evac is landing now. Panther and Tiger Squads are moving through the upper floors, we're gonna pull out as many marines as we can. Get back to the surface and get Strauss back to the Hannibal. | radio; m05_bio; plays by radio; original 10.09 s |
| `vo_marks_marinesget` | markswell | Dropship is dirtside marines. Get to the surface. | radio; m05_bio; plays by radio; original 2.67 s |
| `vo_marks_commandfinordlong` | markswell | Command is finalizing our orders as we speak, the long and short of it is that we aren't going in with the Nexus assault. They've got something else planned for us, Sci-Tech has uncovered something critical inside the Strogg data, and until that information is fully decoded, we are in a holding pattern. | human; m06_mcc; original 13.44 s |
| `vo_marks_dekgetsci` | markswell | Dekard, get to Sci-Tech and see where Tak is with the decryption efforts. Dismissed. | human; m06_mcc; original 4.18 s |
| `vo_marks_dekprettybsy` | markswell | [distracted] Dekard, I'm pretty busy at the moment | human; m06_mcc, Markswell +use; original 1.7 s |
| `vo_marks_dekordersci` | markswell | Dekard, didn't I order you to get to Sci-Tech? | human; m06_mcc, Markswell +use; original 2.07 s |
| `vo_marks_takwaitfor` | markswell | Tak is waiting for you in Sci-tech Dekard, get moving. | human; m06_mcc, Markswell +use; original 2.51 s |
| `vo_marks_thiwasthear` | markswell | This was the area we received heavy air defense fire, I'm positive there is a key Strogg position near those mountains | human; m06_mcc; original 5.09 s |
| `vo_marks_dekgettodef` | markswell | Dekard, get to a perimeter defense gun, now! | radio; m06_mcc; plays by radio; original 2.19 s |
| `vo_marks_attfalcspeed` | markswell | Attention Falcon squad, once those ground forces are away, everybody report to the speeder hanger immediately- we have new orders! | radio; m06_mcc; plays by radio; original 6.34 s |
| `vo_marks_falcgetto` | markswell | Falcon, get to the speeder hanger, double time it! | radio; m06_mcc; original 2.01 s |
| `vo_marks_dekweneedspeed` | markswell | Dekard, we need you at the speeder hanger now! Move it marine! | radio; m06_mcc; original 2.82 s |
| `vo_marks_dekwherehell` | markswell | [shouting] Dekard, where the hell are you?! | radio; m06_mcc; original 1.29 s |
| `vo_marks_dekgoodnex` | markswell | Dekard, good. The Nexus assault has lifted off, but we have an enormous problem. Tak... | human; m06_mcc; original 4.88 s |
| `vo_marks_wetrycomm` | markswell | We've tried to communicate this data to the Nexus assault forces, but the Squib attack has cut off our communication. So our only chance here is to strike at the Valkaryne where they least expect it. Inside the Makron Cryogenics facility. | human; m06_mcc; original 10.91 s |
| `vo_marks_dektimeshort` | markswell | Dekard, time is short - you and these men need to haul ass to the Cryogenics facility, the rest of us are staying behind to scuttle the MCC so the Squibs don't capture it. | human; m06_mcc; original 8.41 s |
| `vo_marks_youonlyfew` | markswell | You'll only have a few minutes to clear the MCC blast radius. Go as fast as you can Dekard, get to the Cryogenics facility before the Strogg finish locking down the access lines The race is on. | human; m06_mcc; original 9.24 s |
| `vo_marks_moveout5` | markswell | [shouting] Move out! | human; m06_mcc; original 0.93 s |
| `vo_marks_getmovoverr` | markswell | Get moving Dekard, this ship's gonna be totally overrun in minutes! | human; m06_mcc, Markswell +use; original 2.79 s |
| `vo_marks_gettospeed` | markswell | Get to your speeder! We'll be leaving via dropship, don't worry about us! | human; m06_mcc, Markswell +use; original 3.22 s |
| `vo_marks_nexrely` | markswell | The Nexus assault is relying on your success, go! | human; m06_mcc, Markswell +use; original 2.83 s |
| `vo_marks_nosuch` | markswell | [relieved] No such luck, Tak. The dropships cleared the Hannibal right before it went critical. We're already en route to Nexus waypoint, but you boys better move, the Strogg are already shutting down the locks. Good luck, Falcon Squad. | radio; m07_race; plays by radio; original 10.82 s |
| `vo_marks_watchfalcon` | markswell | Watch out Falcon, you've got heavy Strogg flyers inbound your position! | radio; m07_race; plays by radio; original 3.13 s |
| `vo_marks_falconsqkn` | markswell | [urgent] Falcon Squad, Kain just killed the Makron! Dekard, get moving, you've got to take out the Makron Guardian before she manages to raise a new Makron. Hurry, Sergeant. We're not going to get another chance at this. | radio; m08_cryo; plays by radio; original 10.22 s |
| `vo_marks_stroggos` | markswell | [concerned] Looks like the Strogg are on to us, Falcon Squad. We're seeing unprecedented data transfers across multiple facilities all across Stroggos. They're preemptively backing up data from the Nexus. | radio; m08_cryo; plays by radio; original 8.73 s |
| `vo_marks_deknexusdest` | markswell | [triumphant] Dekard, the Nexus has been destroyed and the command stream is severed. Strogg forces are going berserk. We've got seven separate reports of entire Strogg battalions destroying each other. They're falling apart, Sergeant. | radio; m09_valk; plays by radio; original 10.9 s |
| `vo_marks_dekemclear` | markswell | Dekard... come in... Dekard. The EM interference has cleared up... whatever you did has set... | radio; m09_valk; plays by radio; original 4.35 s |
| `vo_marks_dekhugeenrgy` | markswell | [urgent] Dekard, we're reading a huge energy spike right underfoot. Looks like that entire facility's about to go nuclear. Get out of there, double time, Solider. | radio; m09_valk; plays by radio; original 7.5 s |
| `vo_marks_godekk` | markswell | [shouting] Go Dekard! | radio; m09_valk; plays by radio; original 0.74 s |
| `vo_marks_wecanhldps` | markswell | We can't hold this position for long Dekard, get going! | radio; m09_valk; plays by radio; original 2.25 s |
| `vo_marks_srysrg` | markswell | [regretful] I'm sorry Sergeant, we can't hold this position! | radio; m09_valk; plays by radio; original 2.17 s |
| `vo_marks_dekyougot` | markswell | [urgent] Dekard, you've got less than a minute to get the hell outta there! | radio; m09_valk; plays by radio; original 2.28 s |
| `vo_marks_dek3min` | markswell | [urgent] Dekard, you've got less than three minutes to get the hell outta there! | radio; m09_valk; plays by radio; original 2.57 s |
| `vo_marks_dek2min` | markswell | [urgent] Dekard, you've only got two minutes to get out of there! | radio; m09_valk; plays by radio; original 2.12 s |
| `vo_marks_30sec` | markswell | [shouting] 30 seconds! | radio; m09_valk; plays by radio; original 0.88 s |
| `vo_marks_dekusecoldcan` | markswell | [urgent] Dekard, that fire's still burning! Get on that cold cannon and put it out, now! | radio; m03; openQ4 original line (user's request, 29 November 2026): his second order to put the cargo fire out with the cold cannon, played by radio about 15 s into the 40 s fire if it still burns (oq4_m03::remindCargoFire); no alpha recording, so it plays only in openQ4's voice |
| `vo_marks_pain1` | markswell | [grunts in pain] Ngh! | human; combat bark (pain); openQ4 original line, no alpha recording |
| `vo_marks_pain2` | markswell | [pained] Agh! I'm hit. | human; combat bark (pain); openQ4 original line, no alpha recording |
| `vo_marks_pain3` | markswell | [pained grunt] Ugh! Keep firing! | human; combat bark (pain); openQ4 original line, no alpha recording |
| `vo_marks_die1` | markswell | [cries out in agony] Aaagh! | human; combat bark (death); openQ4 original line, no alpha recording |
| `vo_marks_die2` | markswell | [dying groan] Ugh... carry on... | human; combat bark (death); openQ4 original line, no alpha recording |
| `vo_marks_die3` | markswell | [screams in agony] Nnngh! | human; combat bark (death); openQ4 original line, no alpha recording |
| `vo_marks_contact` | markswell | [shouting] Contact! Weapons free! | human; combat bark (enemy_default); openQ4 original line, no alpha recording |
| `vo_marks_hostahead` | markswell | [shouting] Hostiles ahead! Engage! | human; combat bark (enemy_default); openQ4 original line, no alpha recording |
| `vo_marks_highgrnd` | markswell | [shouting] Above us! High ground! | human; combat bark (enemy_high); openQ4 original line, no alpha recording |
| `vo_marks_uphigh` | markswell | [shouting] Hostiles up high! | human; combat bark (enemy_high); openQ4 original line, no alpha recording |
| `vo_marks_leftflank` | markswell | [shouting] Contact, left flank! | human; combat bark (enemy_left); openQ4 original line, no alpha recording |
| `vo_marks_yourleft` | markswell | [shouting] Dekard, your left! | human; combat bark (enemy_left); openQ4 original line, no alpha recording |
| `vo_marks_rightflank` | markswell | [shouting] Right flank! Right flank! | human; combat bark (enemy_right); openQ4 original line, no alpha recording |
| `vo_marks_yourright` | markswell | [shouting] Dekard, on your right! | human; combat bark (enemy_right); openQ4 original line, no alpha recording |
| `vo_marks_rearcontact` | markswell | [shouting] Rear contact! Behind us! | human; combat bark (enemy_back); openQ4 original line, no alpha recording |
| `vo_marks_watchsix` | markswell | [shouting] Watch your six, marine! | human; combat bark (enemy_back); openQ4 original line, no alpha recording |
| `vo_marks_mandown` | markswell | [grim] Man down! Hold the line! | human; combat bark (mandown); openQ4 original line, no alpha recording |
| `vo_marks_lostone` | markswell | [grim] We lost one. Make it count. | human; combat bark (mandown); openQ4 original line, no alpha recording |
| `vo_marks_hostdown` | markswell | [firm] Hostile down. | human; combat bark (victory); openQ4 original line, no alpha recording |
| `vo_marks_tgtneut` | markswell | [calm] Target neutralized. | human; combat bark (victory); openQ4 original line, no alpha recording |
| `vo_marks_oneless` | markswell | [dry] That's one less. | human; combat bark (victory); openQ4 original line, no alpha recording |
| `vo_marks_fineshoot` | markswell | [approving] Fine shooting, Sergeant! | human; combat bark (niceshot); openQ4 original line, no alpha recording |
| `vo_marks_nicework` | markswell | [warm] Nice work, Dekard. | human; combat bark (niceshot); openQ4 original line, no alpha recording |
| `vo_marks_checkfire` | markswell | [stern] Check your fire, marine! | human; combat bark (checkfire); openQ4 original line, no alpha recording |
| `vo_marks_holdfire` | markswell | [shouting] Hold your fire! Friendly! | human; combat bark (checkfire); openQ4 original line, no alpha recording |
#### Awakening Mitchell re-voiced (72 clips, 3051 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `vo_mitch_heydarn` | mitchell | [nervous] Hey Darnell, you think those EMP jockeys will actually get the job done? | human; m01_stranarus_trench; original 3.38 s |
| `vo_mitch_dnttellwetk` | mitchell | [nervous] Don't tell me we're already takin' fire. | human; m01_stranarus_trench; original 2.31 s |
| `vo_mitch_grabhand` | mitchell | [shouting] Grab my hand! | human; m01_stranarus_trench; original 1.4 s |
| `vo_mitch_ltshldjam` | mitchell | [panicked] Lieutenant! The shoulder harnesses are jammed. | human; m01_stranarus_trench; original 2.53 s |
| `vo_mitch_therenothing2` | mitchell | [sad] There's nothing I can do for him. | human; m01_stranarus_trench; original 1.59 s |
| `vo_mitch_mostmed` | mitchell | Most of my medical equipment blew out when our dropship was hit. | human; m01_stranarus_trench, Mitchell +use; original 2.88 s |
| `vo_mitch_ivedoneall` | mitchell | I've done all I can for these guys without my equipment. | human; m01_stranarus_trench, Mitchell +use; original 2.44 s |
| `vo_mitch_keepeyeatlas` | mitchell | Keep an eye out for the Atlas or Hades medics. | human; m01_stranarus_trench, Mitchell +use; original 2.15 s |
| `vo_mitch_termbetter` | mitchell | This terminal better be the one, we need to get the hell outta here. | human; m02_trian; original 2.91 s |
| `vo_mitch_thereanother` | mitchell | [shouting] There's another one! | human; m02_trian; original 1.07 s |
| `vo_mitch_pain` | mitchell | [grunts in pain] Urrggh! | human; m02_trian; original 0.99 s |
| `vo_mitch_cntholdlng` | mitchell | [strained] I can't hold on much longer. | human; m02_trian; original 2.28 s |
| `vo_mitch_pain2` | mitchell | [grunts in pain] Ugh! | human; m02_trian; original 0.99 s |
| `vo_mitch_aswell` | mitchell | [calm] As well as can be expected with three holes in his abdomen. I've got him sedated but we need to keep a close eye on his vitals. | human; m03_airassault; original 5.86 s |
| `vo_mitch_gladfalc` | mitchell | [relieved] I'm glad to be back on board the Falcon. I'll take a heavy gunship over those dropships any day. | human; m03_airassault; original 4.39 s |
| `vo_mitch_holyshit` | mitchell | [shocked] Holy shit?! We committed more than half our ground forces to those objectives. | human; m03_airassault; original 3.58 s |
| `vo_mitch_soundsside` | mitchell | Sounds like I've been sidelined. | human; m03_airassault, Mitchell +use; original 1.95 s |
| `vo_mitch_guessshort` | mitchell | I guess being shorthanded, we can't afford to lose the only medic. | human; m03_airassault, Mitchell +use; original 2.95 s |
| `vo_mitch_roger1` | mitchell | Roger. | radio; m03_airassault; plays by radio; original 0.88 s |
| `vo_mitch_trianthrupt` | mitchell | [panicked] The Trianthinide cargo just ruptured, we've got shrapnel all over the place down here! | radio; m03_airassault; plays by radio; original 3.45 s |
| `vo_mitch_damnrazor` | mitchell | [alarmed] Damn! Our guest from Razor squad just took some shrapnel! | radio; m03_airassault; plays by radio; original 2.79 s |
| `vo_mitch_navayouneedmed` | mitchell | Navajas, you need medical? | radio; m03_airassault; plays by radio; original 1.21 s |
| `vo_mitch_whoacargo` | mitchell | [shouting] Whoa, cargo fire! | radio; m03_airassault; original 1.82 s |
| `vo_mitch_onit` | mitchell | On it. | human; m04_prison; original 0.47 s |
| `vo_mitch_doorsec` | mitchell | Door secure. | radio; m04_prison; plays by radio; original 0.93 s |
| `vo_mitch_letshell` | mitchell | Let's get the hell outta here then, get to Strauss... | radio; m04_prison; plays by radio; original 2.0 s |
| `vo_mitch_theresome` | mitchell | There's something coming up that lift | human; m04_prison; original 1.28 s |
| `vo_mitch_whathelldo` | mitchell | [nervous] What the hell do they do down here? | human; m05_bio; original 1.76 s |
| `vo_mitch_youheartht` | mitchell | [nervous] You hear that? | human; m05_bio; original 0.74 s |
| `vo_mitch_thatsndmar` | mitchell | [frightened] That... That sounded like marines. | human; m05_bio; original 1.81 s |
| `vo_mitch_butthose` | mitchell | [horrified] But those screams. I... | human; m05_bio; original 0.92 s |
| `vo_mitch_nahafraid` | mitchell | [nervous] Nah, I'm afraid of what's in it. | human; m05_bio; original 1.44 s |
| `vo_mitch_wegonna` | mitchell | We're gonna have to find a way into that control room. | human; m05_bio; original 2.1 s |
| `vo_mitch_thereexhaust` | mitchell | There should be an exhaust vent somewhere for that field generator | radio; m05_bio; plays by radio; original 2.41 s |
| `vo_mitch_deklookex` | mitchell | Dekard, look for an exhaust vent attached to that field generator | radio; m05_bio; plays by radio; original 2.91 s |
| `vo_mitch_dektryblow` | mitchell | Dekard, try blowing up the field generator, it's in there somewhere! | radio; m05_bio; plays by radio; original 3.2 s |
| `vo_mitch_damnmarst` | mitchell | [sad] Damn, that marine didn't stand a chance. I couldn't do anything for him. | human; m05_bio; original 3.47 s |
| `vo_mitch_wowcanyou` | mitchell | [uneasy] Wow, can you imagine what goes on in this place? | human; m05_bio, Mitchell +use; original 2.53 s |
| `vo_mitch_oncewe` | mitchell | Once we find Strauss, I'll feel much better. | human; m05_bio, Mitchell +use; original 2.14 s |
| `vo_mitch_icantwait` | mitchell | I can't wait to get the hell outta here. | human; m05_bio, Mitchell +use; original 1.58 s |
| `vo_mitch_fieldgen` | mitchell | Field generator is down Dekard. Good work. | radio; m05_bio; plays by radio; original 2.05 s |
| `vo_mitch_whatdonestrg` | mitchell | [horrified] What have they done? How can the Strogg do this? | human; m05_bio; original 2.53 s |
| `vo_mitch_nothinggd` | mitchell | [grim] Nothing good happens to humans in this place. | human; m05_bio; original 2.25 s |
| `vo_mitch_theycom` | mitchell | They're coming. | human; m05_bio; original 0.65 s |
| `vo_mitch_takeco` | mitchell | Take cover. | human; m05_bio; original 0.76 s |
| `vo_mitch_covm` | mitchell | Cover me. | human; m05_bio; original 0.63 s |
| `vo_mitch_underhvyfr` | mitchell | I'm under heavy fire. | human; m05_bio; original 1.19 s |
| `vo_mitch_check6` | mitchell | Check your six. | human; m05_bio; original 0.95 s |
| `vo_mitch_theyflnk` | mitchell | They're trying to flank. | human; m05_bio; original 1.11 s |
| `vo_mitch_tolft` | mitchell | To the left. | human; m05_bio; original 0.82 s |
| `vo_mitch_comingin` | mitchell | Coming in from the right. | human; m05_bio; original 1.02 s |
| `vo_mitch_getdwn` | mitchell | [shouting] Get down! | human; m05_bio; original 0.88 s |
| `vo_mitch_chkdoor` | mitchell | Check the door. | human; m05_bio; original 0.96 s |
| `vo_mitch_mitchhowget` | mitchell | [surprised] Mitchell, Dekard, Falcon squad...how did you get down here? | human; m05_bio; original 2.98 s |
| `vo_mitch_somestim` | mitchell | [calm] Some stims and a medpak and he'll come around | human; m05_bio; original 2.1 s |
| `vo_mitch_therestrss` | mitchell | There's Strauss, we need to try and get him down | human; m05_bio; original 2.0 s |
| `vo_mitch_dektrystop` | mitchell | Dekard, try to stop or slow down this machine! | human; m05_bio; original 2.55 s |
| `vo_mitch_budge` | mitchell | [straining hard] Arrghh... It won't budge! | human; m05_bio; original 1.54 s |
| `vo_mitch_gethim` | mitchell | [desperate] I can't get him out! | human; m05_bio; original 1.06 s |
| `vo_mitch_needfollw` | mitchell | We need to follow him! Let's go Dekard! | human; m05_bio; original 1.83 s |
| `vo_mitch_thereheis` | mitchell | There he is. | human; m05_bio; original 0.78 s |
| `vo_mitch_iseehim` | mitchell | I see him | human; m05_bio; original 0.72 s |
| `vo_mitch_therestrss2` | mitchell | There's Strauss. | human; m05_bio; original 0.96 s |
| `vo_mitch_gotletout` | mitchell | It's got to let out somewhere! | human; m05_bio; original 1.33 s |
| `vo_mitch_wecangetst` | mitchell | Here, we can get Strauss out here. | human; m05_bio; original 1.63 s |
| `vo_mitch_whathll` | mitchell | [shocked] What the hell? | human; m05_bio; original 0.93 s |
| `vo_mitch_arrrg` | mitchell | [screams in agony] Arrrghhh! | human; m05_bio; original 1.01 s |
| `vo_mitch_needtogetdown` | mitchell | There's Strauss, we need to get down there! | human; m05_bio; original 1.58 s |
| `vo_mitch_stopmachine` | mitchell | [desperate] Damnit, I can't stop this machine! | human; m05_bio; original 1.71 s |
| `vo_mitch_letout` | mitchell | This machine has to let out somewhere, we need to follow him. | human; m05_bio; original 2.3 s |
| `vo_mitch_dooropen` | mitchell | I should be able to open this door so we can follow him | human; m05_bio; original 2.12 s |
| `vo_mitch_there` | mitchell | [shouting] There! | human; m05_bio; original 0.34 s |

#### Awakening Navajas re-voiced (120 clips, 5651 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `vo_nava_yeahone` | navajas | [weary] Yeah, one of these days we'll get a nice candy ass assignment like that, instead of all the shit work they keep throwin our way. | human; m01_stranarus_trench; original 5.18 s |
| `vo_nava_sodrnspill` | navajas | So Darnell, spill it - what's the scoop on the new sarge? | human; m01_stranarus_trench; original 3.1 s |
| `vo_nava_seegrn` | navajas | [shouting] See you on the ground! | human; m01_stranarus_trench; original 1.35 s |
| `vo_nava_formintro` | navajas | [cold] Formal introductions can wait Sergeant, needless to say, I'm your demolitions expert. | human; m01_stranarus_trench, Navajas +use; original 4.33 s |
| `vo_nava_letschatob` | navajas | Let's chat after we've accomplished our objective. | human; m01_stranarus_trench, Navajas +use; original 2.21 s |
| `vo_nava_timeisshort` | navajas | [cold] Time is short Sergeant, you do your job, I'll do mine. | human; m01_stranarus_trench, Navajas +use; original 3.08 s |
| `vo_nava_obvioyouhr` | navajas | [dismissive] Obviously you didn't hear the lieutenant. | human; m01_stranarus_trench, Navajas +use; original 1.8 s |
| `vo_nava_blsenoughchrg` | navajas | Blast door. I don't have enough charges to get through. | human; m01_stranarus_trench; original 2.63 s |
| `vo_nava_strgg1` | navajas | [shouting] Strogg! | human; m01_stranarus_trench; original 1.2 s |
| `vo_nava_damnyoutakec` | navajas | Damn. You take care of this one too, Tak? | human; m01_stranarus_trench; original 2.21 s |
| `vo_nava_thenwedoitmy` | navajas | Then we do it my way. Give me a minute and I'll make us an entrance. Watch my back. | human; m01_stranarus_trench; original 3.95 s |
| `vo_nava_herewegset` | navajas | Here we go. Setting the first charge. | human; m01_stranarus_trench; original 1.89 s |
| `vo_nava_seconchrg` | navajas | Second charge in place. One more. | human; m01_stranarus_trench; original 2.25 s |
| `vo_nava_thatsit` | navajas | That's it. Everybody back. Clear. Clear. | human; m01_stranarus_trench; original 2.6 s |
| `vo_nava_demvawaychrg` | navajas | Dekard, move away from the charges! | human; m01_stranarus_trench; original 1.7 s |
| `vo_nava_thosechrglive` | navajas | Those charges are live, get back! | human; m01_stranarus_trench; original 1.91 s |
| `vo_nava_detonat` | navajas | [shouting] Detonating! | human; m01_stranarus_trench; original 0.93 s |
| `vo_nava_wegotcom` | navajas | [shouting] We've got company! | human; m01_stranarus_trench; original 1.31 s |
| `vo_nava_nounless` | navajas | Not unless you want this entire area to cave in. | human; m01_stranarus_trench; original 2.26 s |
| `vo_nava_supplyahd` | navajas | The supply tunnels should be ahead. | human; m01_stranarus_trench; original 1.54 s |
| `vo_nava_sndslkstrogg` | navajas | [sarcastic] Sounds like a Strogg problem, not mine. | human; m01_stranarus_trench; original 2.31 s |
| `vo_nava_razor16surv` | navajas | This must be Razor 16, no survivors. | human; m01_stranarus_trench; original 2.95 s |
| `vo_nava_killit` | navajas | [shouting] Kill it! | human; m01_stranarus_trench; original 0.68 s |
| `vo_tak_theybothdest` | navajas | They're both nearly destroyed. | human; m01_stranarus_trench; original 1.58 s |
| `vo_tak_itdest` | navajas | It's nearly destroyed. | human; m01_stranarus_trench; original 1.19 s |
| `vo_nava_itlooklkatlas` | navajas | It looks like Atlas almost breached this door, a couple of charges should finish the job. | human; m01_stranarus_trench; original 4.11 s |
| `vo_nava_takoncerep` | navajas | Tak, once the walker is repaired, I'll blow the door. | human; m01_stranarus_trench; original 2.71 s |
| `vo_nava_firstchrg` | navajas | First charge in place. | radio; m01_stranarus_trench; plays by radio; original 1.33 s |
| `vo_nava_secondchrg` | navajas | Second charge up. | radio; m01_stranarus_trench; plays by radio; original 1.18 s |
| `vo_nava_thatitdr` | navajas | [shouting] That's it. Door is ready! | human; m01_stranarus_trench; original 1.58 s |
| `vo_nava_dekmvawaychrgs` | navajas | Dekard, move away from the charges! | human; m01_stranarus_trench; original 1.83 s |
| `vo_nava_thosechrglv` | navajas | Those charges are live, get back! | human; m01_stranarus_trench; original 1.97 s |
| `vo_nava_detonating` | navajas | [shouting] Detonating! | radio; m04_prison; plays by radio; original 0.94 s |
| `vo_nava_strgincom1` | navajas | [shouting] Strogg incoming! | human; m01_stranarus_trench; original 1.21 s |
| `vo_nava_blowdoor2` | navajas | [shouting] Blowing the door! | human; m01_stranarus_trench; original 1.05 s |
| `vo_nava_ltdektak` | navajas | Lieutenant, Dekard and Tak are inbound with walker support, I'm coming back around on foot. | human; m01_stranarus_trench; original 4.57 s |
| `vo_nav_tre_stay` | navajas | I'll stay here and keep Tak covered. | human; m01_stranarus_trench; original 1.57 s |
| `vo_nava_doyouneed` | navajas | Do you need something? | human; m02_trian, Navajas +use; original 0.99 s |
| `vo_nava_whatseems` | navajas | What seems to be the problem, sir? | human; m02_trian, Navajas +use; original 1.55 s |
| `vo_nava_isuggpay` | navajas | [cold] I suggest paying attention to the Lieutenant. | human; m02_trian, Navajas +use; original 2.27 s |
| `vo_nava_understood` | navajas | Understood. | human; m02_trian; original 0.87 s |
| `vo_nava_iwilladmit` | navajas | [grudging] I will admit, your effort piloting the walker was exemplary. | human; m02_trian, Navajas +use; original 3.02 s |
| `vo_nava_shouldmv` | navajas | [dismissive] Shouldn't you be moving along Sergeant? | human; m02_trian, Navajas +use; original 1.75 s |
| `vo_nava_orders3` | navajas | I have my orders. | human; m02_trian, Navajas +use; original 1.3 s |
| `vo_nava_howhedo` | navajas | How's he doing doc? | human; m03_airassault; original 1.11 s |
| `vo_nava_considwedid` | navajas | Considering we didn't actually crash after that impact, we got lucky. | human; m03_airassault; original 3.35 s |
| `vo_nava_yeahwellwe` | navajas | Yeah, well, we accomplished the mission. Speaking of which- Tak- what's the verdict on that data we collected? | human; m03_airassault; original 5.51 s |
| `vo_nava_what2` | navajas | [shouting] What?! | human; m03_airassault; original 0.8 s |
| `vo_nava_anothershit` | navajas | [weary] Another shit job.. | human; m03_airassault; original 1.36 s |
| `vo_nava_getintopos` | navajas | Get into position Sergeant. | human; m03_airassault, Navajas +use; original 1.66 s |
| `vo_nava_weneedpost` | navajas | We need you at your post. | human; m03_airassault, Navajas +use; original 1.54 s |
| `vo_nava_munitonline` | navajas | Munitions, online. | radio; m03_airassault; plays by radio; original 1.57 s |
| `vo_nava_dekyounotmiss` | navajas | [sarcastic] Dekard, you're not using your missiles. You do know to operate that equipment, yes? | radio; m03_airassault; original 4.02 s |
| `vo_nava_firemunit` | navajas | I've got a fire in the munitions bay, auto fire suppression isn't kicking in! | radio; m03_airassault; plays by radio; original 3.94 s |
| `vo_nava_firegrow` | navajas | The fire is growing, Dekard. | radio; m03_airassault; plays by radio; original 1.49 s |
| `vo_nava_firedidnt` | navajas | No, the fire didn't reach me. | radio; m03_airassault; plays by radio; original 1.46 s |
| `vo_nava_feedjam` | navajas | I've got a feeder jam back here, I need help clearing the feeders! | radio; m03_airassault; plays by radio; original 3.07 s |
| `vo_nava_detammofeed` | navajas | Dekard, get to the ammo feeder system and wait for my signal. | radio; m03_airassault; plays by radio; original 2.92 s |
| `vo_nava_dammwaitsig` | navajas | [angry] Damnit Dekard! I said wait for my signal, now I need to reset this manually. | radio; m03_airassault; plays by radio; original 3.81 s |
| `vo_nava_okdekon3` | navajas | Okay Dekard, on 3 press the feeder reset, 1, 2, 3.. | radio; m03_airassault; plays by radio; original 4.99 s |
| `vo_nava_isaidon3` | navajas | [angry] I said on 3 damnit! Resetting. | radio; m03_airassault; original 2.58 s |
| `vo_nava_lookinggood` | navajas | Looking good... | radio; m03_airassault; plays by radio; original 1.03 s |
| `vo_nava_jamisfree` | navajas | Jam is free, feeders are operational again. | radio; m03_airassault; plays by radio; original 2.45 s |
| `vo_nava_wearecls` | navajas | [reassuring] We are close my friend, hold tight. | radio; m04_prison; plays by radio; original 1.78 s |
| `vo_nava_planting` | navajas | I'm planting charges, keep clear of the far door. | radio; m04_prison; plays by radio; original 2.3 s |
| `vo_nava_yessir2` | navajas | Yes sir. | human; m04_prison; original 0.84 s |
| `vo_nava_doorsec` | navajas | Door secure. | radio; m04_prison; plays by radio; original 1.0 s |
| `vo_nava_pris_lgun` | navajas | Dekard, before you go, we found this Strogg lightning gun, you might need it | human; m04_prison; original 3.44 s |
| `vo_nava_exttakecare` | navajas | The extraction teams will take care of him, we need to keep moving. | human; m05_bio; original 2.7 s |
| `vo_nava_battfine` | navajas | A little battered, but fine. Aside from shutting down his med-chip, the Strogg didn't do anything to him. From the looks of it, we got here just in time. | human; m05_bio; original 6.78 s |
| `vo_nava_couplehrs` | navajas | Couple hours rest and he'll be back to his old self. | human; m05_bio; original 2.28 s |
| `vo_nava_takebeast` | navajas | [impressed] To take down that beast single-handedly was quite a feat | human; m05_bio, Navajas +use; original 2.55 s |
| `vo_nava_stayshrp` | navajas | Stay sharp Dekard. | human; m05_bio, Navajas +use; original 1.23 s |
| `vo_nava_wealmstout` | navajas | We're almost out of this place. | human; m05_bio, Navajas +use; original 1.59 s |
| `vo_nava_holdfire` | navajas | [shouting] Hold your fire! | human; m06_mcc; original 0.88 s |
| `vo_nava_dekletsgo` | navajas | [shouting] Dekard, let's go! | human; m06_mcc, Navajas +use; original 0.95 s |
| `vo_nava_wehavenotime` | navajas | We have no time to waste! | human; m06_mcc, Navajas +use; original 1.17 s |
| `vo_nava_thepresson` | navajas | [dry] The pressures on now, eh Sarge? | human; m06_mcc, Navajas +use; original 1.63 s |
| `vo_nava_dekshldcom` | navajas | Dekard, I should be coming out right in front of you, follow me! | radio; m07_race; plays by radio; original 2.55 s |
| `vo_nava_lookout2` | navajas | [shouting] Look out! | radio; m07_race; original 0.74 s |
| `vo_nava_boosting` | navajas | [shouting] Boosting! | radio; m07_race; plays by radio; original 0.69 s |
| `vo_nava_useboost` | navajas | [shouting] Use your boost! | radio; m07_race; plays by radio; original 1.07 s |
| `vo_nava_dontlot` | navajas | I don't have a lot of charges, Tak. We blow 'em all here and we may not have enough to take out the guardian. | human; m08_cryo; original 4.55 s |
| `vo_nava_follw` | navajas | I'm following you, Sergeant | human; m08_cryo, Navajas +use; original 1.49 s |
| `vo_nava_roughops` | navajas | [sincere] It's been a rough couple of operations, but you've done very well | human; m08_cryo, Navajas +use; original 2.97 s |
| `vo_nava_nexkill` | navajas | We better get moving, the Nexus assault force could kill the Makron at any time | human; m08_cryo, Navajas +use; original 4.06 s |
| `vo_nava_takhitlite` | navajas | Tak, hit the lights. | human; m08_cryo; original 1.21 s |
| `vo_nava_whyisplc` | navajas | [suspicious] Then why is this place so poorly defended? | human; m08_cryo; original 2.07 s |
| `vo_nava_dntthink` | navajas | I don't think they are. Two well placed charges would nuke that entire coil. | human; m08_cryo; original 4.02 s |
| `vo_nava_smarttak` | navajas | [dry] You're a smart man, there, Tak, but your priorities are a bit out of whack. | human; m08_cryo; original 3.34 s |
| `vo_nava_usecoredis` | navajas | Dekard, use your core cannon to dislodge those stalactites! | human; m08_cryo; original 3.09 s |
| `vo_nava_youhrsmthing` | navajas | You hear something? | human; m08_cryo; original 1.02 s |
| `vo_nava_forgettht` | navajas | Forget that one, Sarge. We'll be here all day if you try and burn through it. We'll take care of this one my way. | human; m08_cryo; original 5.02 s |
| `vo_nava_herewegset2` | navajas | Here we go. Setting the first charge. | human; m08_cryo; original 1.6 s |
| `vo_nava_seconchrg2` | navajas | Second charge in place. One more. | human; m08_cryo; original 1.83 s |
| `vo_nava_thatsit2` | navajas | That's it. Everybody back. Clear. Clear. | human; m08_cryo; original 2.28 s |
| `vo_nava_demvawaychrg2` | navajas | Dekard, move away from the charges! | human; m08_cryo; original 1.7 s |
| `vo_nava_thosechrglive2` | navajas | Those charges are live, get back! | human; m08_cryo; original 1.74 s |
| `vo_nava_detonat2` | navajas | [shouting] Detonating! | human; m08_cryo; original 0.7 s |
| `vo_nava_whathellgo` | navajas | [alarmed] What the hell is going on? | human; m08_cryo; original 1.32 s |
| `vo_nava_shoveit` | navajas | [irritated] Shove it, Darnell | human; m08_cryo; original 1.35 s |
| `vo_nava_thanksdarn` | navajas | [grudging] Thanks Darnell | human; m08_cryo; original 0.82 s |
| `vo_nava_weneedloccryo` | navajas | We need to locate the cryocene purge systems! | human; m08_cryo; original 2.25 s |
| `vo_nava_sorryserg` | navajas | [sad] I'm... sorry, Sarge. Darnell. He was a good soldier. I'm not sure how we'll finish this operation without him. | human; m08_cryo; original 6.37 s |
| `vo_nava_takthatbitch` | navajas | [furious] Tak! That Strogg bitch! She's gonna pay. Dekard, let's go. I'm taking her out if I have to shove my charges up her... | human; m08_cryo; original 6.11 s |
| `vo_nava_letsgonow` | navajas | [shouting] Let's go, Dekard! NOW! | human; m08_cryo; original 1.39 s |
| `vo_nava_wegotfini` | navajas | [shouting] We've got to finish this! | human; m08_cryo; original 1.28 s |
| `vo_nava_notwaitsrg` | navajas | [furious] I'm not waiting, Sarge. I'm taking that bitch out, with or without you. | human; m08_cryo; original 2.98 s |
| `vo_nava_imgonnadest` | navajas | [furious] I'm gonna destroy the Makron, Dekard. Then she'll have nothing to resurrect! | human; m09_valk; original 3.16 s |
| `vo_nava_hurrydek` | navajas | [shouting] Hurry up, Dekard! | human; m09_valk; original 1.03 s |
| `vo_nava_youfast` | navajas | [angry] You can move faster than that, Sergeant! | human; m09_valk; original 1.75 s |
| `vo_nava_youwaitinv` | navajas | [angry] You waiting for an invite? Let's go! | human; m09_valk; original 1.65 s |
| `vo_nava_dontdisapp` | navajas | [angry] Don't disappoint me Sergeant! | human; m09_valk; original 1.41 s |
| `vo_nava_keepcov` | navajas | Keep me covered while I plant these charges Dekard! | human; m09_valk; original 2.11 s |
| `vo_nava_keepthingsoff` | navajas | [shouting] Keep those damn things off of me! | human; m09_valk; original 1.53 s |
| `vo_nava_dekwhere` | navajas | Dekard, where are you? | human; m09_valk; original 1.05 s |
| `vo_nava_plantcharg` | navajas | [grim] I'm planting the charges now; I'm gonna blast this thing into the stratosphere. | human; m09_valk; original 3.17 s |
| `vo_nava_almstdone` | navajas | Almost done, Dekard. Let's blow this thing and get the hell out of here. | human; m09_valk; original 3.2 s |
| `vo_nava_getdet` | navajas | Dekard, get down, I'm about to detonate! | human; m09_valk; original 1.7 s |
| `vo_nava_die` | navajas | [screams in agony] Arrrghhh! | human; m09_valk; original 0.85 s |

#### Awakening Dekard re-voiced (12 clips, 504 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `vo_dek_takinpos` | dekard | Tak? I'm in position. You ready? | radio; m02_trian; plays by radio; original 2.12 s |
| `vo_dek_yrguess` | dekard | [dry] Your guess is as good as mine. | radio; m02_trian; plays by radio; original 1.51 s |
| `vo_dek_rptlattrans` | dekard | [concerned] Repeat last transmission. Tak? Tak? | radio; m02_trian; plays by radio; original 2.85 s |
| `vo_dek_taktube` | dekard | Tak, where's Strauss' tube going? | human; m04_prison; original 1.86 s |
| `vo_dek_rogthat` | dekard | Roger that. | human; m04_prison; original 1.05 s |
| `vo_dek_wegotstrss` | dekard | [grim] We've got Strauss, Mitchell is dead, ready for evac. | human; m05_bio; original 3.2 s |
| `vo_dek_yessir5` | dekard | Yes sir. | human; m05_bio; original 0.7 s |
| `vo_dek_taknavast` | dekard | Tak, Navajas, you hold back with Strauss, Darnell and I will clear out the exit halls, you move up when we call all clear. | human; m05_bio; original 6.78 s |
| `vo_dek_youtwoete` | dekard | You two keep a close eye on Strauss, make sure nothing happens to him | human; m05_bio; original 2.93 s |
| `vo_7_6_2` | dekard | [firm] Stand down Marine. | human; m06_mcc; original 1.34 s |
| `vo_7_6_4` | dekard | [firm] He's a marine. He has a job to do. | human; m06_mcc; original 2.16 s |
| `vo_7_6_5` | dekard | [firm] And so do you. | human; m06_mcc; original 0.94 s |

#### Awakening Meakim re-voiced (14 clips, 934 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `vo_fox2_youshutdwn` | meakim | [relieved] You guys from Falcon squad? Great. We need your tech to shut down these processing conveyors, so we can get these marines out. | human; m04_prison; the Fox meeting (foxSquad1Meeting, aiSpeakWait); original 5.62 s |
| `vo_fox2_meakimpap` | meakim | [wry] I'm Meakim, and that's Pappas. Glad you could join us here in this sweet little resort. | human; m04_prison, Fox Marine 2 +use; his first busy reply when the player uses him (the map's lipsync_talk_primary); original 3.72 s |
| `vo_fox2_welosttech` | meakim | [tired] We lost our tech about three hours ago. | human; m04_prison, Fox Marine 2 +use; his second busy reply (the map's lipsync_talk_secondary); original 2.04 s |
| `vo_fox2_roughrider` | meakim | [dry] It's been a rough ride in this place without somebody who can navigate these Strogg interfaces. | human; m04_prison, Fox Marine 2 +use; his third busy reply (the map's lipsync_talk_loop_1); original 3.78 s |
| `vo_fox2_excellent` | meakim | [pleased] Excellent. | human; m04_prison; after Tak stops the conveyors (takHelpsPappas, aiSpeakWait); original 0.62 s |
| `vo_fox2_ltrosedone` | meakim | [reporting] Lieutenant Rose, we are done with Falcon here. What are your orders? | human; m04_prison; his wrist-com report to Rose (aiSpeakComlinkWait: face to face with the com animation); original 3.07 s |
| `vo_fox2_okviacrawl` | meakim | [casual] Okay Falcon, we made it in here via the ceiling crawlspaces, but you should be able to meet up with the rest of Fox through that door. | human; m04_prison; pointing Falcon to the door (takHelpsPappas, aiSpeak); original 5.62 s |
| `vo_fox2_enjoyview` | meakim | [deadpan] Don't mind me, Sarge. I'm just enjoying the view. | human; m04_prison; busy 4 (lipsync_busy_4); openQ4 original line (30 November 2026): the alpha gave him nothing here; no alpha recording, so it plays only in openQ4's voice |
| `vo_fox2_watchfire` | meakim | [alarmed] Whoa, whoa! Friendly! Watch your fire! | human; m04_prison; checkfire (lipsync_checkfire); openQ4 original line (30 November 2026): the alpha gave him nothing here; no alpha recording, so it plays only in openQ4's voice |
| `vo_fox2_lookasquib` | meakim | [annoyed] Hey! Do I look like a Squib to you? | human; m04_prison; checkfire (lipsync_checkfire); openQ4 original line (30 November 2026): the alpha gave him nothing here; no alpha recording, so it plays only in openQ4's voice |
| `vo_fox2_threehours` | meakim | [incredulous] Three hours in this place, and you're the one who shoots me? | human; m04_prison; checkfire (lipsync_checkfire); openQ4 original line (30 November 2026): the alpha gave him nothing here; no alpha recording, so it plays only in openQ4's voice |
| `vo_fox2_pain1` | meakim | [grunts in pain] Ugh! | human; m04_prison; pain (lipsync_pain); openQ4 original line (30 November 2026): the alpha gave him nothing here; no alpha recording, so it plays only in openQ4's voice |
| `vo_fox2_pain2` | meakim | [pained] Agh! Damn it! | human; m04_prison; pain (lipsync_pain); openQ4 original line (30 November 2026): the alpha gave him nothing here; no alpha recording, so it plays only in openQ4's voice |
| `vo_fox2_pain3` | meakim | [wincing] Hngh... that's gonna leave a mark. | human; m04_prison; pain (lipsync_pain); openQ4 original line (30 November 2026): the alpha gave him nothing here; no alpha recording, so it plays only in openQ4's voice |

#### Awakening Rose re-voiced (17 clips, 1085 characters)

| ID | Voice | Text | Notes |
| --- | --- | --- | --- |
| `vo_fox1_thisisrose` | rose | [urgent] This is Lieutenant Rose from Fox squad to any marines with a tech in the Prison facility, requesting immediate assistance. | radio; m04_prison; plays by radio; original 5.35 s |
| `vo_fox1_rogfalcsplit` | rose | [urgent] Roger, Falcon, we are split up and both groups need immediate assistance. | radio; m04_prison; plays by radio; original 3.3 s |
| `vo_fox1_pointdir` | rose | [clipped] Point them in our direction, we have an entire cell block to recover. | radio; m04_prison; plays by radio; original 2.9 s |
| `vo_fox1_whereareyou` | rose | [urgent, impatient] Where are you, Falcon squad? We need you here ASAP. | radio; m04_prison; the alpha plays it nowhere; openQ4 plays it by radio (oq4_m04_v4::roseOnTheWay, about 60 s after the door locks behind Falcon at the conveyors if Falcon has not reached his cell block); original 2.41 s |
| `vo_fox1_falcdouble` | rose | [shouting] Falcon squad, double time it! | radio; m04_prison; the alpha plays it nowhere; openQ4 plays it by radio (oq4_m04_v4::roseOnTheWay, about 100 s after the door locks if Falcon still has not reached his cell block); original 1.65 s |
| `vo_fox1_copymovein` | rose | [clipped] Copy that, we are moving in. | radio; m04_prison; plays by radio; original 1.63 s |
| `vo_fox1_keepsquiboffa` | rose | [shouting] Keep these squibs off of us! | radio; m04_prison; the alpha plays it nowhere; openQ4 plays it by radio (oq4_m04_v4::roseCellBlock, when the lower cells open and Strogg come for his lower team); original 1.53 s |
| `vo_fox1_damcover` | rose | [shouting, under fire] Damn it, we need cover! | radio; m04_prison; the alpha plays it nowhere; openQ4 plays it by radio (oq4_m04_v4::roseCellBlock, once the lower team's second cell is open); original 1.35 s |
| `vo_fox1_extractcomp` | rose | [breathless, relieved] Extraction complete. | radio; m04_prison; plays by radio; original 1.31 s |
| `vo_fox1_thanksfalc` | rose | [tired, sincere] Thanks, Falcon, we couldn't have done this without you. Now get back to your objective. | radio; m04_prison; plays by radio; original 3.61 s |
| `vo_fox1_roggetout` | rose | [clipped] Roger that, Falcon, we'll get him out. | radio; m04_prison; plays by radio; original 1.54 s |
| `vo_fox1_conveyors` | rose | [urgent] Falcon, my first group's at the conveyors. Get your tech to them. | radio; m04_prison; openQ4 original line (user's choice, 30 November 2026): oq4_m04_v4::roseConveyors, 75 s after his call if Falcon has not reached Meakim and Pappas; no alpha recording, so it plays only in openQ4's voice |
| `vo_fox1_holding` | rose | [urgent, strained] We're holding the cell block. Come in hot, they're all over us. | radio; m04_prison; openQ4 original line (user's choice, 30 November 2026): oq4_m04_v4::roseOnTheWay, about 15 s after the door locks behind Falcon at the conveyors; no alpha recording, so it plays only in openQ4's voice |
| `vo_fox1_behindyou` | rose | [shouting] Falcon, behind you! Contacts at your back! | radio; m04_prison; openQ4 original line (user's choice, 30 November 2026): oq4_m04_v4::roseCellBlock, as Strogg come in behind the cell block about 15 s after his 'moving in'; no alpha recording, so it plays only in openQ4's voice |
| `vo_fox1_firstcell` | rose | [clipped] First cell's open. Medics, move! | radio; m04_prison; openQ4 original line (user's choice, 30 November 2026): oq4_m04_v4::roseCellBlock, when Tak opens the first upper cell; no alpha recording, so it plays only in openQ4's voice |
| `vo_fox1_lowerteam` | rose | [clipped] Upper cells clear. Lower team, go! | radio; m04_prison; openQ4 original line (user's choice, 30 November 2026): oq4_m04_v4::roseCellBlock, when the last upper cell opens and the lower break begins; no alpha recording, so it plays only in openQ4's voice |
| `vo_fox1_bestman` | rose | [steady] Copy that. He's one of my best. Bring him back in one piece. | radio; m04_prison; openQ4 original line (user's choice, 30 November 2026): oq4_m04_v4::roseBestMan, answering Darnell's radio call that a Fox marine goes with Mitchell (vo_darn_foxmeet); that marine dies beside Mitchell in m05; no alpha recording, so it plays only in openQ4's voice |
