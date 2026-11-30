# The Awakening's characters

A dossier of every character who speaks in Quake 4: The Awakening: who they
are, what happens to them, how they think and how they talk, and how the
alpha's recordings sound. It is the brief for designing ElevenLabs voices and
writing their prompts, in the way the Valkaryne's voice was designed (see
[The Valkaryne re-voiced](voice-generation-breakdown.md#the-valkaryne-re-voiced)).
Assessed on 28 November 2026 from the installed Awakening content
(`q4xbase`) and the retail Quake 4 assets.

## Using this for voice design

- **Designed voices only.** Every recorded line in the expansion is a real
  actor's performance. ElevenLabs needs the owner's consent to clone a voice,
  so openQ4 designs original voices and never clones, remixes or derives from
  the alpha's takes ([Decisions before generating](voice-generation-breakdown.md#decisions-before-generating)).
- **One character, one voice.** A designed voice beside an actor's takes
  sounds like a second person, which is why the Valkaryne lost all of her
  original lines at once. A new line for a recorded character means either
  re-voicing all of that character's lines ([the cast](#the-cast-at-a-glance)
  gives the size) or leaving the line out. Characters with no recordings (the
  m01 draft's marines, Trager) have no such constraint.
- **The measurements describe the role, not the actor.** Pitch, range and
  pace show where a character sits in its scenes and against its squadmates,
  so a designed voice fits the mix and stays distinct. They are not a target
  to imitate.
- **Evidence is cited by line ID.** An ID such as `vo_nava_formintro` names
  the sound declaration. Its words are in the content's `sound/*_vo.sndshd`
  description and `lipsync/*_vo.lipsync` caption, and in
  [`voice-generation-lines.json`](voice-generation-lines.json) where a line is
  listed there. This page paraphrases the dialogue and does not reproduce it.
- **Not judged here: accent, timbre and exact age.** Nobody has listened to
  the alpha's takes for this assessment. Decide those by ear before writing
  them into a prompt, and do not infer an accent from a surname or a head
  model.
- **Voice Design limits.** A description is at most 500 characters. The
  preview text should be original lines in the character's register, as the
  Valkaryne's was. Generate speech dry: openQ4's processing adds radio, rooms
  and machines afterwards.

## Sources and method

| Source | What it gives |
| --- | --- |
| Writers' scripts, `scripts/maps/*_vo.script` (ten files, not loaded by the game) | 1,504 lines attributed to 109 speakers in comments, in the writers' order, with `+use` and "Over Radio" tags |
| Sound declarations, `sound/*_vo.sndshd` | 1,526 lines whose description names a speaker, and the samples they play |
| Lip-sync declarations, `lipsync/*.lipsync` | 1,559 captions |
| `def/ai/persona.def`, `def/levels/*.def`, the maps | Names, ranks, head models, weapon classes |
| Mission scripts (`scripts/maps/*.script`, `maps/game/*.script`) | Who is present in each scene, and how each squadmate dies |
| Retail Quake 4 (`pak010.pk4` sound declarations) | Strauss's established character, the Tetranode and the Patton |
| The recordings (`sound/vo_english/<mission>/*.wav`, 44.1 kHz) | Measurements below |

**Measurements.** Each recorded line was measured for its length; its active
speech (10 ms frames within 25 dB of its loudest and above −40 dBFS); words
per second of active speech; its fundamental frequency (F0) by a YIN-style
autocorrelation (60-450 Hz, 40 ms frames), as the line's median, 10th and
90th percentile; and its active RMS level. A character's figure is the median
over its lines. Lines are split by register:

- **Conversation:** the `+use` replies, spoken when the player talks to a
  character. Calm, and the best guide to the speaking voice.
- **Exposition:** lines of ten words or more.
- **Barks:** lines of four words or fewer, mostly shouted. Least reliable,
  since shouting can mislead pitch tracking.

The range in semitones is between the 10th and 90th percentiles: a wide range
is an animated delivery, a narrow one a flat or controlled one.

**Not covered.** No listening pass. The 922 recordings no declaration reaches,
in older mission folders, were not transcribed (that needs a Whisper download;
see decision 4 of the breakdown), and nor were the 45 recorded m07 race radio
lines, which have captions but no named speaker.

## The story the voices tell

The Awakening runs beside retail Quake 4's campaign, during the second
invasion of Stroggos. Its squad, Falcon, never meets Rhino squad's Corporal
Kane (spelt "Kain" in most of the expansion's lines), but it lives in his
war: the EMP convoys sent against the Tetranode are wiped out while Falcon is
in the field, his Stroggification is the talk of the MCC, and his killing of
the Makron is the starting gun for the finale. The SMC is the marine command; Sci-Tech its technical branch; the GOC
ground operations; the Hannibal the MCC; "Squibs" the marines' slang for the
Strogg.

| Map | What happens | Who carries it |
| --- | --- | --- |
| m01, Stranarus Trench (two maps) | Operation Citadel: Falcon squad, with Atlas walkers and Hades infantry, hits one of the Strogg's oldest raw-materials facilities while Operation Advantage's EMP convoys go for the Tetranode. Lieutenant Markswell presents Sergeant Dekard Chase, newly transferred, to the squad. The dropship is hit, killing Atkins and Townsend, and Vansen sets down short of the landing zone. The squad fights up the trench; Tak finds a Strogg "cold fire" freeze cannon and repairs the walkers; Navajas blows the doors. | Tak, Markswell, Darnell, Navajas, Vansen |
| m02, Trianfac | Razor 16's last two survivors; the generator overload against repair bots; GOC changes the objective to an unlocked Nexus access point. Dekard opens a data stream that raises the alarm and brings a Tank. Vansen's gunship extracts them. | Tak, Markswell, Darnell, Razor 16 |
| m03, air assault | On the gunship, Markswell's briefing: the facility is destroyed, every EMP convoy wiped out, a new Makron in charge, the data encrypted. Only Strauss can decrypt it, and he is alive and bound for bio-processing. Then a running air battle, fires and a cargo dump. | Tak (most of it), Markswell, Vansen, Darnell, Navajas, Mitchell |
| m04, prison | Tak tracks Strauss's med-chip from the control room while Fox squad frees prisoners. Strauss is sent down to bio-processing. | Tak, Darnell, Markswell, Fox squad |
| m05, bio-processing | Dekard and Mitchell go down with Viper squad's survivors. The Pain Lord processes marines. Mitchell is killed reaching for Strauss; Strauss is rescued. | Mitchell, Tak, Strauss, Darnell, Viper squad |
| m06, the MCC | Aboard the Hannibal: a general's commendation; gossip about Kain. Strauss leaves his decryption to Tak, who finds the Makron Guardian: the Valkaryne. The Strogg board the MCC. Markswell sends Falcon to the Makron cryogenics facility and stays to scuttle the ship. | The MCC's crew, Tak, Markswell, Strauss, the announcer |
| m07, the races | Speeders through closing locks; the Hannibal explodes behind them; Darnell takes Anchor squad by another route. | Tak, Darnell, Navajas |
| m08, Cryofac | Tak, Navajas and Dekard go in; Darnell's fireteam catches up. The Valkaryne kills Darnell in the freezer and, as Kain kills the Makron and a new one comes online, kills Tak. Navajas swears revenge. | Tak, Navajas, Darnell, the Valkaryne, Markswell by radio |
| m09, the Valkaryne's lair | Navajas goes after the Makron eggs and she kills him. The boss fight; the Nexus falls; Markswell and Vansen get Dekard out before the facility goes up. | Navajas, the Valkaryne, Markswell, Vansen |

Of Falcon squad, only Dekard and Markswell survive. Atkins and Townsend die in
the dropship in m01, and then the deaths escalate towards the Valkaryne:
Mitchell dies to the Pain Lord (`prebossCinematic` in `m05_bio.script`), and
the other three to her: Darnell under her ceiling drop, Tak impaled through a
window (`FinalValkaryne`), Navajas taken off a Makron egg transport
(`navajasDies`).

## The cast at a glance

Lines and characters of text are counted from the sound declarations
(conversation replies included). The m01 draft's lines, which have neither
recordings nor declarations, are counted separately.

| Character | Rank and role | Heard in | Fate | Lines declared / recorded | Characters | Draft-only lines |
| --- | --- | --- | --- | --- | --- | --- |
| [Dekard Chase](#dekard-chase) | Sergeant; Falcon's sergeant; the player | m02, m04-m06 | Survives | 14 / 12 | 517 | 1 |
| [Markswell](#lieutenant-markswell) | Second lieutenant; Falcon's commander | m01-m09 | Survives | 189 / 189 | 12,644 | 10 |
| [Tak](#tak) | Private; Sci-Tech technician | m01-m08 | Killed by the Valkaryne, m08 | 365 / 364 | 18,028 | 18 |
| [Darnell](#darnell) | Private first class, acting as corporal; shotgun | m01-m08 | Killed by the Valkaryne, m08 | 165 / 164 | 6,564 | 12 |
| [Navajas](#navajas) | Private; demolitions | m01-m09 | Killed by the Valkaryne, m09 | 121 / 121 | 5,178 | 0 |
| [Mitchell](#mitchell) | Private; medic | m01-m05 | Killed by the Pain Lord, m05 | 72 / 72 | 2,691 | 0 |
| [Vansen](#vansen) | Pilot of the Falcon | m01-m03, m05, m09 | Survives | 51 / 51 | 2,315 | 0 |
| [Strauss](#strauss) | Private; Rhino squad's tech (retail) | m04-m06 | Returns to Rhino squad | 25 / 25, plus 54 retail barks | 2,177 | 0 |
| [The Valkaryne](#the-valkaryne) | The Makron Guardian | m08-m09 | Killed, m09 | 37 / 37, re-voiced | 740 | 0 |

The two of Dekard's lines without recordings are empty duplicates of recorded
ones ([m06 empty entries](awakening-missing-voice-lines.md#m06-empty-entries-5-closed-duplicates)).
Tak's and Darnell's missing ones are called by nothing
([m01 Darnell and Tak](awakening-missing-voice-lines.md#m01-darnell-and-tak-2-closed-called-by-nothing)).
Navajas's six m08 charge lines name a folder that does not exist, and
openQ4's content repairs play their recordings. Tak alone speaks a quarter of
the expansion.

### How the principals sound in the alpha

F0 in Hz as median (10th-90th percentile, range in semitones); pace in words
per second of speech; a dash where a register has too few lines.

| Character | Recorded | Conversation | Exposition | Barks | Pace (conversation / exposition) |
| --- | --- | --- | --- | --- | --- |
| Navajas | 4.3 min | 135 (118-143, 3.4) | 137 (119-162, 5.3) | 153 | 4.2 / 4.6 |
| Mitchell | 2.2 min | 138 (126-168, 5.0) | 188 (161-226, 5.9) | 284 | 4.5 / 4.8 |
| Tak | 15.9 min | 148 (129-170, 4.8) | 161 (132-189, 6.3) | 233 | 4.6 / 4.6 |
| Strauss | 1.7 min | 155 (124-191, 7.5) | 159 (127-198, 7.6) | - | 4.8 / 4.2 |
| Dekard | 0.5 min | - | 166 (135-182, 5.1), 2 lines | - | - / 5.2 |
| Markswell | 10.8 min | 167 (143-188, 4.7) | 172 (147-190, 4.3) | 208 | 4.4 / 4.5 |
| Darnell | 5.9 min | 169 (142-233, 8.6) | 173 (151-221, 6.5) | 308 | 4.5 / 4.8 |
| Vansen | 2.3 min | - | 253 (218-355, 8.5) | 295 | - / 3.5 |
| The Valkaryne (alpha) | 2.3 min | - | 150 (108-173, 8.1), mid-length lines | 144 (116-183, 7.9) | under 1 word per second on her short lines |

What the numbers say:

- **Navajas is the lowest and the flattest**, and he hardly rises when he
  shouts (153 Hz): control is his whole voice.
- **Mitchell's calm voice is low, but alarm lifts it furthest**, about an
  octave from conversation to barks: fear is his signature.
- **Darnell has the widest swing and the highest shouts** (8.6 semitones
  talking, barks at 308 Hz): the loudest, most animated man in the squad.
- **Markswell has the narrowest exposition range**, and after Navajas the
  smallest climb to his barks: steady command.
- **Strauss has the widest exposition range and the fastest conversation**:
  the lecturer.
- **Tak's exposition widens to 6.3 semitones**: he gets animated when he
  explains.
- **Vansen is the slowest of the principals after the Valkaryne**: radio
  cadence.

### Keeping the squad apart

Falcon's six marines talk over each other and over the radio, so their
designed voices need clear water between them:

| Character | Pitch, within the squad | Movement | Pace | Energy | What sets him apart |
| --- | --- | --- | --- | --- | --- |
| Navajas | Lowest | Flattest | Even | Low, contained | Dry, cold control; breaks only in m08-m09 |
| Markswell | Middle | Steady | Measured | Firm | The officer: warm authority, briefing clarity |
| Dekard | Middle-low | Moderate | Brisk on the few lines he has | Understated | The quiet one; never louder than his squad |
| Tak | Middle | Lively when explaining | Quick | Bright | Curiosity and precision; a smile in the voice |
| Darnell | Middle, shouts highest | Widest | Fast | Highest | Swagger, laughter, the big shout |
| Mitchell | Low calm, highest alarm | Rises under fear | Fast | Nervous | The youngest-sounding; fear in the voice |

## The principals

### Dekard Chase

**Identity.** Sergeant (`persona_q4x_dekard_sgt`, with his own head,
`char_q4x_marinehead_dekard`); the player. Transferred to Falcon squad shortly
before it deployed from the Patton; Falcon is his first command
(`vo_marks_ateastman`, `vo_tak_sothisfirst`, `vo_marks_iknowfirstdek`). He
fought through the Strogg invasion of Earth beside Markswell and Darnell, and
Markswell calls him the best non-commissioned officer in the outfit
(`vo_marks_ateastman`, `vo_darn_yeahknwdek`).

**Arc.** He arrives as the outsider the squad sizes up: Navajas asks Darnell
for the gossip on him (`vo_nava_sodrnspill`). He drives the walker, fights
off the Tank, kills the Pain Lord single-handed (`vo_nava_takebeast`) and
brings Strauss back, which makes him famous on the MCC
(`vo_mccaugh_falcsqisinall`, `vo_mcken_ihrdwhat`; in the m01 draft, an
admirer asks to transfer to his squad, `vo_4_8_16`, `vo_4_8_17`). Then he
loses Mitchell, Darnell, Tak and Navajas, and is the last of his squad on the
ground when Markswell and Vansen pull him out of Cryofac.

**Personality.** Mostly drawn by others: steady, capable, brave to the point
of legend. In his own lines he is laconic. He keeps radio discipline
(`vo_dek_rptlattrans`, `vo_dek_rogthat`) and deflects with a shrug
(`vo_dek_yrguess`). Command shows in two places. In m05 he reports Mitchell's
death in the same breath as the evacuation call (`vo_dek_wegotstrss`), then
places the squad around Strauss (`vo_dek_taknavast`, `vo_dek_youtwoete`). On
the MCC he shuts down a marine's hostility to Kain in three short sentences,
standing up for a man the ship distrusts (`vo_7_6_2`, `vo_7_6_4`,
`vo_7_6_5`).

**How he talks.** Short declaratives, orders and radio procedure. On record he
never swears and never raises his voice in conversation.

**The alpha's take.** Twelve lines, half a minute: too little to characterise.
Two long lines sit at 166 Hz and run fast (5.2 words per second).

**Voice direction.** Understated, mid-low and even: a veteran's economy,
authority without a bark. Keep him quieter than Markswell and warmer than
Navajas, so the player's own voice never upstages the squad.

**Voice.** Re-voiced on 29 November 2026 with a voice the user designed from
this brief; see [Dekard re-voiced](voice-generation-breakdown.md#dekard-re-voiced).

### Lieutenant Markswell

**Identity.** Second Lieutenant Markswell (`persona_q4x_markswell_lt`, head
`char_marinehead_gen_african_american`, armed with a hyperblaster), Falcon
squad's commander: "Lieutenant" or "LT" to the squad. He served on Earth with
Dekard and Darnell.

**Arc.** m01: presents Dekard and briefs Operation Citadel
(`vo_marks_ateastman`, `vo_marks_oklisten`), splits the squad to fix the
walkers (`vo_marks_twowalkfl`). m02: runs the sabotage and passes on GOC's new
objective (`vo_marks_okfalcgoc`). m03: the briefing in three parts, good news,
bad news and worse news (`vo_marks_goodbadworse`, `vo_marks_goodfirst`,
`vo_marks_worsenews`, `vo_marks_nowbadnews`), then commands the gunship's
defence. m04: catches up by radio, then holds the control room so Dekard can
go for Strauss (`vo_marks_wealmost`, `vo_marks_dekholdpos`). m05: on the radio,
bringing in the evacuation (`vo_marks_niceevac`). m06: keeps
Falcon out of the Nexus assault until the data is decoded
(`vo_marks_commandfinordlong`), then sends Dekard to the cryogenics facility
and stays behind to scuttle the MCC (`vo_marks_dektimeshort`,
`vo_marks_gettospeed`). He survives the Hannibal (`vo_marks_nosuch`) and is
Falcon's voice from then on: Kain has killed the Makron
(`vo_marks_falconsqkn`), the Nexus is down (`vo_marks_deknexusdest`), the
facility is going critical, and in the last minute he apologises that the
extraction cannot hold (`vo_marks_srysrg`).

**Personality.** A professional officer who believes in his sergeant. He
vouches for Dekard in public (`vo_marks_ateastman`) and reassures him in
private (`vo_marks_iknowfirstdek`). He has no patience for dawdling, and his
replies escalate in steps: `vo_marks_getmov`, then `vo_marks_deknottell`; in
m04 `vo_marks_getnow`, `vo_marks_areyouhard`, `vo_marks_holdposition`. He has
a dry wit under pressure (the three-part briefing; the "fireworks" of
`vo_marks_hadesatlas`). He uses Earth's suffering to steady his men
(`vo_marks_iknowshort`), praises generously (`vo_marks_grtworkdek`,
`vo_marks_niceshootgun`), and takes the hard job himself when the MCC has to be
scuttled.

**How he talks.** The briefing register: complete, ordered sentences,
operation names, call signs, unit names; "gentlemen", "marines" and "people";
a name first, then the order. "Roger", "double time it", "on me". Moderate
profanity, mostly "hell". He never panics on record: even in m03's damage
chaos his lines stay orders. He uses "Squibs" now and then.

**The alpha's take.** 189 lines, 10.8 minutes. Conversation at 167 Hz,
exposition at 172 Hz with the narrowest range in the squad (4.3 semitones),
and barks that climb only to 208 Hz. An even 4.4-4.5 words per second.

**Voice direction.** Authoritative and warm-firm: a commander who briefs well
and is obeyed without shouting. In m05 and from m07 on he is heard only by
radio, so his voice must stay clear when band-limited. Warmer and more open
than Navajas, steadier than Darnell.

**Open lines.** Ten in the m01 draft (Viper squad's briefing, the dropship
crash, radio orders), of which `vo_4_2_11` to `vo_4_2_13` are placed in the
battle. `vo_4_2_12` has no recording of his, which is decision 2 of the
breakdown.

**Voice.** Re-voiced on 29 November 2026 with a voice the user designed from
this brief; his radio lines go through retail Quake 4's radio. The prompt and
the pipeline are in
[Markswell re-voiced](voice-generation-breakdown.md#markswell-re-voiced).

### Tak

**Identity.** Private Tak (`persona_q4x_tak_pvt`, head
`char_marinehead_gen_asian`), Falcon squad's Sci-Tech technician
(`char_q4x_marine_tech`), and the expansion's main speaker: 365 lines, a
quarter of all its dialogue.

**Arc.** m01: introduces himself with a jab at grunts, answering Darnell's
orders (`vo_tak_heycorptak`); finds the cold-fire cannon and hands it to Dekard
(`vo_tak_strggweapnseen`); brings two walkers back to life
(`vo_tak_okactuator` to `vo_tak_babyalive`). m02: Trianthinide lessons
(`vo_tak_strgmine`, `vo_tak_triandamn`); discovers the unlocked Nexus access
point (`vo_tak_ltaccord`) and is overjoyed by the data (`vo_tak_keepopensome`,
`vo_tak_yessfalc`). m03: calls the air battle (about ninety lines of contacts,
vectors and damage) and dumps the burning cargo. m04-m05: tracks Strauss from
the control room and talks Dekard down to him by radio; horrified by the bio
labs (`vo_tak_hangonlord`, `vo_tak_adpsero`). m06: decodes the data and names
the Valkaryne (`vo_tak_numrefvalk`, `vo_tak_wefindec`, `vo_tak_valkact`,
`vo_tak_datapoint`). m08: leads into Cryofac in wonder, mourns Darnell, and
dies on the Valkaryne's claw as the new Makron comes online
(`vo_tak_readingsorts`, `vo_tak_die`).

**Personality.** The curious optimist, and the story's explainer.

- **Proud of his craft.** Sci-Tech against the grunts (`vo_tak_heycorptak`),
  joking that the job description never mentioned this
  (`vo_tak_dntrecallsci`).
- **Generous.** He improves his squad's weapons without being asked
  (`vo_tak_holdupdek`, `vo_tak_dekletmstrg`).
- **Awed by Strogg engineering, even in danger**: the cryocene plant, the
  temperature differential, the first human eyes to see the place
  (`vo_tak_lookathis`, `vo_tak_iwonder`, `vo_tak_yourealize`). Navajas tells
  him his priorities are out of order (`vo_nava_smarttak`).
- **Morally shaken** by what the Strogg do to marines (`vo_tak_adpsero`).
- **The squad's peacemaker.** He explains Navajas to Dekard
  (`vo_tak_speaknava`, `vo_tak_anyboderth`) and teases Navajas to his face
  (`vo_tak_alwaysblow`).
- **Modest.** He calls himself no match for Strauss (`vo_tak_maynotknw`), and
  Strauss, who rates few people, names Tak the only mind in Sci-Tech fit to
  finish his work (`vo_strauss_leftdecrypt`).
- **Loyal.** When Navajas calls the dead Darnell a good soldier, Tak corrects
  him: a good man (`vo_tak_darnman`).

**How he talks.** Two registers. The technical one: long, enthusiastic
explanations with jargon used exactly (Trianthinide, drive pistons, hydraulic
governor, cryocene), and progress counted aloud (power at 25, 50 and 75 per
cent; relays one to four; generator levels). The military one: clipped
callouts with clock positions and vectors. His exclamations are surprise more
than anger ("Whoa", "Wow", "Holy shit", "Good Lord"). He says "Strogg", never
"Squibs". Dekard is "Sarge" or "Dekard"; Markswell "Lieutenant".

**Emotional range.** Delight, focus, alarm, horror in the bio labs, grief for
Darnell, terror as the cryocene floods (`vo_tak_cantfeelhand`), a death
scream.

**The alpha's take.** 364 lines, 15.9 minutes. Conversation at 148 Hz,
exposition at 161 Hz widening to 6.3 semitones, barks at 233 Hz; 4.6 words
per second.

**Voice direction.** Young adult, quick, bright and articulate: enthusiasm
when he explains, crispness in the callouts, warmth underneath. He must carry
long technical sentences without sounding like an announcer. Much of m03-m05
is on the radio.

**Open lines.** Eighteen in the m01 draft (charges, the uplink, callouts).

**Voice.** Re-voiced on 29 November 2026 with a voice the user designed from
this brief; his radio lines go through retail Quake 4's radio, measured. The
prompt and the pipeline are in
[Tak re-voiced](voice-generation-breakdown.md#tak-re-voiced).

### Darnell

**Identity.** Private First Class in his persona (`persona_q4x_darnell_pfc`,
head `char_marinehead_gen_white_2`, a shotgun marine), but the squad treats
him as its corporal: Tak's m01 introduction addresses him as Corporal, and he
gives Navajas and Tak their orders (`vo_nava_shutupnav`, which is his line).
He fought on Earth with Dekard and Markswell.

**Arc.** m01: vouches for the new sergeant (`vo_darn_yeahknwdek`), reassures
the nervous medic (`vo_darn_stopworry`), and stays behind to cover Mitchell
and the wounded. m02: strains with Mitchell to hold a door up for Dekard and
Tak. m03: a gunner on the topside turret. m04: holds the control room around
Tak. m05: grieves for Mitchell (`vo_darn_dammitch`). m06: almost shoots Dekard
in the chaos (`vo_darn_wasted`). m07: splits off with Anchor squad
(`vo_darn_sargeem`). m08: makes a showman's entrance to rescue the squad
(`vo_darn_private`, `vo_darn_whatmattb`), and dies in the freezer under the
Valkaryne's ceiling drop, in the middle of a joke about karma
(`vo_darn_holyshitcold`, `vo_darn_die`).

**Personality.** The squad's morale.

- **Bravado and swagger**: the Squibs stand no chance (`vo_darn_squibsdont`),
  "Uncle Darnell" (`vo_darn_whatmattb`).
- **Nostalgia for Earth with Dekard**: raising hell again, the good old days
  (`vo_darn_darndekrais`, `vo_darn_justlikeold`, `vo_darn_thisreminsthat`).
- **Protective and paternal** with Mitchell, whom he calls "doc" and "Mitch"
  (`vo_darn_calmmitch`), and the grief, when it comes, is open.
- **Humour as armour.** When nobody thanks him, he lets the pause hang and
  answers himself (`vo_darn_solaterthn`).
- **Practical field sense**: the cold cannon through the heat exchanger
  (`vo_darn_thistunn`).

**How he talks.** Colloquial American soldier talk with dropped endings, the
most profanity in the squad, and nicknames: Mitch, doc, Sarge, boys. Short
exclamations; he names Dekard constantly. He says "Squibs".

**The alpha's take.** 164 lines, 5.9 minutes. Conversation at 169 Hz with the
widest range of anyone (8.6 semitones); exposition at 173 Hz and 4.8 words per
second, the fastest in the squad; barks at 308 Hz, the highest.

**Voice direction.** Big, warm and loud, laughter close to the surface, grit
in the shouts. Let the swagger vary from take to take (lower stability). His
few quiet lines, Mitchell's death above all, must land.

**Voice.** Re-voiced on 28 November 2026 with a designed voice that keeps the
overdone tough-guy act; the prompt and the pipeline are in
[Darnell re-voiced](voice-generation-breakdown.md#darnell-re-voiced).

**Open lines.** Twelve in the m01 draft.

### Navajas

**Identity.** Private Navajas (`persona_q4x_navajas_pvt`, with his own head,
`char_q4x_marinehead_navajas`), Falcon squad's demolitions expert, as he
introduces himself (`vo_nava_formintro`). His head is retail Cortez's with its
own skin (`navajashead`). The m01 definitions give him Darnell's persona by
mistake (`m01_stranarus_trench.def`), so in both m01 maps he wears Darnell's
name and head; his own appear from m02.

**Arc.**

- **m01:** cold to the new sergeant (`vo_nava_formintro`,
  `vo_nava_timeisshort`, `vo_nava_obvioyouhr`). He grumbles that Falcon always
  gets the dirty work (`vo_nava_yeahone`) and blows his doors his own way
  (`vo_nava_thenwedoitmy`).
- **m02:** grants that Dekard's walker driving was exemplary
  (`vo_nava_iwilladmit`).
- **m03:** loses his temper when Dekard jumps his countdown on the ammunition
  feeders (`vo_nava_dammwaitsig`, `vo_nava_isaidon3`).
- **m04-m05:** "my friend" for the first time (`vo_nava_wearecls`); the Pain
  Lord kill was quite a feat (`vo_nava_takebeast`).
- **m08:** tells Dekard he has done well through hard operations
  (`vo_nava_roughops`); dry exchanges with Tak (`vo_nava_whyisplc`, `vo_nava_smarttak`),
  a snap at Darnell and a grudging thanks (`vo_nava_shoveit`,
  `vo_nava_thanksdarn`). He mourns Darnell as a soldier (`vo_nava_sorryserg`).
  Tak's death breaks him into fury (`vo_nava_takthatbitch`) and he will not
  wait for Dekard (`vo_nava_notwaitsrg`).
- **m09:** sets out to destroy the Makron so she has nothing to resurrect
  (`vo_nava_imgonnadest`), drives Dekard on (`vo_nava_dontdisapp`,
  `vo_nava_youwaitinv`), plants his charges, and the Valkaryne takes him on the
  egg transport (`vo_nava_die`).

**Personality.** A guarded professional. Tak explains that he lost a lot of
friends on Earth and is slow to warm to anyone from the Earth defence
(`vo_tak_speaknava`, `vo_tak_anyboderth`), so his coldness to Dekard is grief
rather than contempt. His sarcasm cuts (`vo_nava_sndslkstrogg`,
`vo_nava_dekyounotmiss`). He is proud of doing it his way
(`vo_nava_forgettht`), impatient and exacting, and gives respect slowly and
formally. When he finally breaks, the control turns into reckless vengeance.

**How he talks.** Formal and correct: "Sergeant" until he warms ("my friend"
once in m04, "Sarge" from m06), and "Sergeant" again as a goad in m09.
Complete, clipped sentences and understatement. Little profanity until
m08-m09, when it turns vicious. He never says "Squibs". His
charge litany is word for word the same in m01 and m08 (`vo_nava_herewegset`,
`vo_nava_seconchrg`, `vo_nava_thatsit`, `vo_nava_detonat`): it is his ritual.

**The alpha's take.** The lowest and flattest voice in the squad:
conversation at 135 Hz across only 3.4 semitones, exposition at 137 Hz, barks
at only 153 Hz. 4.2-4.6 words per second.

**Voice direction.** Low, dry and controlled, a little weary; contempt carried
by understatement, not volume. His m08-m09 rage is the first time he loses
control, so the voice must be able to crack. Steady generation for most of his
lines, looser for the rage.

**Voice.** Re-voiced on 29 November 2026 with a voice the user designed from
this brief, generated steady with his rage looser, as above; see
[Navajas re-voiced](voice-generation-breakdown.md#navajas-re-voiced).

### Mitchell

**Identity.** Private Mitchell (`persona_q4x_mitchell_pvt`, head
`char_marinehead_gen_white`), Falcon squad's medic (`char_q4x_marine_medic`):
"doc". He is on his first tour (`vo_darn_dammitch`).

**Arc.** m01: asks Darnell whether the EMP crews will pull it off
(`vo_mitch_heydarn`); has lost most of his kit in the crash and has done all
he can for the wounded without it (`vo_mitch_mostmed`, `vo_mitch_ivedoneall`).
m02: holds the door with Darnell. m03: looks after Razor squad's wounded
survivor (`vo_mitch_aswell`) and is kept off the line as the only medic
(`vo_mitch_soundsside`, `vo_mitch_guessshort`). m05: the bio-processing level
frightens and appals him (`vo_mitch_whatdonestrg`, `vo_mitch_nothinggd`); he
introduces himself and Dekard to Viper squad (`vo_mitch_mitchhowget`),
patches up their tech, follows Strauss down with Dekard, and is killed by the
Pain Lord as he reaches to free him (`vo_mitch_wecangetst`,
`vo_mitch_whathll`, `vo_mitch_arrrg`).

**Personality.** Earnest, anxious and compassionate. He is clinical and sure
in his work (the patient report in `vo_mitch_aswell`), quick to fear, but he
goes forward anyway. He grieves the marines he cannot save
(`vo_mitch_damnmarst`). A Fox squad marine calls him twitchy
(`vo_fox5_yourmeds`) and mocks him for being afraid of the dark; he answers
honestly that he fears what is in it (`vo_mitch_nahafraid`).

**How he talks.** Plain, polite and young: questions and worries; medical
words when he works; squad callouts in m05. "Holy shit" is surprise, not
bravado.

**The alpha's take.** 72 lines, 2.2 minutes. Conversation at 138 Hz,
exposition at 188 Hz and 4.8 words per second, barks at 284 Hz: the biggest
climb from calm to alarm in the squad.

**Voice direction.** The youngest-sounding marine: lighter, softer, sincere,
with nervous energy that speeds him up when he is afraid. He must still hold a
clinical calm for his patient report.

**Voice.** Re-voiced on 29 November 2026 with a voice the user designed from
this brief; see [Mitchell re-voiced](voice-generation-breakdown.md#mitchell-re-voiced).

### Vansen

**Identity.** The pilot of dropship Falcon (m01) and gunship Falcon 1
(m02-m03), who radios the Hannibal in m05 and flies the m09 extraction. A
woman: Markswell sends the squad out on her word, calling her "the lady"
(`vo_marks_hrdlady`). She has no face in the game; she is only heard.

**Personality.** An unflappable professional. She speaks in procedure:
headings, times to station, engine percentages, signal checks. Her humour is
dry (`vo_vansen_gunfalc1`, `vo_vansen_holdlunch`). She is honest about her
limits (`vo_vansen_cntholdpos`, `vo_vansen_weouttime`) and stays controlled
while her own ship fails around her (the m03 engine chain, from
`vo_vansen_porteng80` to `vo_vansen_portenginback`). At the end her urgency is
for her passengers (`vo_vansen_wegonow`).

**How she talks.** Radio procedure, call signs, digits as aviators say them,
and short reports. Light profanity only when the engine burns.

**The alpha's take.** 51 lines, 2.3 minutes, all radio. Exposition at 253 Hz
with a wide radio lilt (8.5 semitones) and 3.4-3.5 words per second: the
slowest of the principals after the Valkaryne.

**Voice direction.** An adult woman, confident, crisp and unhurried, dry
rather than bubbly. The game adds the radio. She is the only female human
principal, so she must not drift towards the announcer's flatness.

### Strauss

**Identity.** Private Johann Strauss of Rhino squad (`persona_q4x_strauss_pvt`,
which inherits Rhino's persona; head `char_marinehead_strassa`), one of three
techs in the SMC who can decrypt Strogg data, and the only one on the ground
(`vo_tak_sciconftac`). He is retail Quake 4's character. There he introduces
himself to Kane as someone Kane will have heard of; his squadmates call him a
genius and a pain; gossip says he lost a comfortable tech posting after a
shouting match with a general; and on the second MCC visit a marine mentions
the adventure he had after the Strogg captured him. The Awakening is that
adventure.

**Arc.** Captured while trying to disable the Tetranode with his squad
(`vo_strauss_confmak`). He is held in the prison under a med-chip and moved
down to bio-processing, heard only muffled in his tube (`vo_strauss_muff`,
`vo_strauss_muffled`). Rescued in m05, he identifies the Pain Lord's machine
as a device for uploading human minds to the Nexus (`vo_strauss_obvcap`,
`vo_strauss_revealnex`, `vo_strauss_iassure`). On the MCC he has written the
decryption algorithms in a day; he hands the work to Tak and leaves for the
Nexus assault with Rhino squad (`vo_strauss_workingondata` to
`vo_strauss_waitingrh`), which is where retail finds him.

**Personality.** Superior, pedantic and self-regarding.

- His thanks are formal and brief (`vo_strauss_gratitude`); his first
  complaint is that his rescuers might leave him behind
  (`vo_strauss_allthat2`).
- He corrects their technique within minutes of being freed
  (`vo_strauss_dobypass`, `vo_strauss_stepas`, `vo_strauss_infutur`).
- He believes intellect will win the war (`vo_strauss_itoldcmdint`), that
  losing him to the Strogg would have lost it (`vo_strauss_youshouldcmd`), and
  that the Nexus assault cannot succeed without him (`vo_strauss_likehelp`).
- He blames his squadmates for ignoring his requests for protection
  (`vo_strauss_sqlist`).
- He is clinically fascinated even by what nearly happened to him
  (`vo_strauss_iassure`).
- Yet he credits what he judges deserving: Dekard's skill, Tak's intellect
  (`vo_strauss_leftdecrypt`).

**How he talks.** Formal complete sentences, few contractions, an elevated
vocabulary (inefficient, proceed, succumbed), lectures rather than
conversation, no swearing, no "Squibs". Dekard is Sergeant, or Sergeant Chase.

**The alpha's take.** 25 lines (two tagged "Strauss (response)" and
"Struass"), plus three takes nothing declares (`strauss_afterall.wav`,
`strauss_assureyou.wav`, `strauss_crtdown.wav`). None is a retail recording or
retail wording (checked 28 November against every retail sound description
and file). Measured over 23 lines, 1.7 minutes: conversation at 155 Hz with a
7.5-semitone range, the lecturer's melody, at 4.8 words per second, the
fastest conversational pace of the principals.

**Retail barks.** His persona inherits retail's `lipsync_strauss_1`, so his
54 pain, death, combat, thanks and armour-repair barks (`vo_9_7_*`) are
retail Quake 4's Strauss recordings. Some address "Corporal Kane", wrong for
Dekard. A new voice for him has to cover these too, or the barks keep the
retail actor beside it.

**Voice direction.** Crisp, precise and superior; quick and articulate, with
an over-pronounced, slightly theatrical melody; cool rather than loud.
**Caution:** players know Strauss from retail Quake 4, so a designed voice
changes a known character; listen to retail's Strauss before designing one.
Re-voiced on 29 November in a designed voice (the first one supplied was a
clone and was refused); his retail barks stay
([Strauss re-voiced](voice-generation-breakdown.md#strauss-re-voiced)).

### The Valkaryne

**Identity.** The Makron Guardian. When a Makron falls she awakens another
and channels the Nexus's data into it; because she filters that data herself,
she can work without the Nexus (Tak's decoding, `vo_tak_wefindec`,
`vo_tak_valkact`, `vo_tak_datapoint`). Cryofac holds perhaps hundreds of
Makrons in stasis. Her model is a pale human face sealed into a crowned war
machine.

**Arc.** She watches Falcon through Cryofac's monitors (`vo_valk_iseeyou`).
She drops on Darnell from the freezer ceiling; she smashes through a window,
impales Tak and speaks over his death as the new Makron rises
(`vo_valk_reborn` to `vo_valk_racedies`). In m09 she taunts through the
level, takes Navajas from the egg transport, docks behind the Makron sphere
and dies, still claiming the hive (`vo_valk_impstrgg2`).

**Personality and speech.** Absolute, declarative and short. She speaks as
herself and as the hive, and the switch between "I" and "we" is the
character (`vo_valk_iamthestrg2`, `vo_valk_impstrgg2`). Her taunts dwell on
humanity's futility (`vo_valk_useless`, `vo_valk_nohope`, `vo_valk_defeat`,
`vo_valk_persist2`) and on conversion (`vo_valk_racewill`,
`vo_valk_deathserv`, `vo_valk_human2`). She laughs once (`vo_valk_laff2`).

**Voice.** Decided and shipped: openQ4's designed machine voice, whose
description, settings and processing are in
[The Valkaryne re-voiced](voice-generation-breakdown.md#the-valkaryne-re-voiced).
The alpha's alto sat at 144-150 Hz across 7.9 semitones, at under a word a
second.

## Supporting characters

Heard in a level or two. "Recorded" is lines with a sample; F0 is the
conversation figure where there is one, otherwise exposition.

### Razor 16 (m02, m03)

The last two survivors of the Razor 16 dropship crash, sent to retrieve
Trianthinide samples. Two voices: the first (21 recorded, exposition 201 Hz,
tense) leads Falcon to the generators and overloads them; the second (6)
asks Markswell about the EMP convoys and is wounded. The names do not
settle: the first voice makes the radio call as Sergeant Garrett
(`vo_razor1_garret`) and then introduces himself as Corporal Gray, standing
beside Sergeant Garrett (`vo_razor1_damnglad`); the defs name `CPL Gray` and
`PFC Garrett`, and the MCC has a different Garrett, a tech by a broken door
(`vo_garrett_door`). A Razor survivor rides the gunship in m03 as Mitchell's
patient, "our guest". Voice: worn, grateful, professional; the first voice
higher and more strained than Falcon's men.

### Fox squad (m04, m05)

One of three squads clearing the Strogg prisons, beside the medlabs.

- **Lieutenant Rose** (`fox marine 1`, 11 recorded, a man, heard only by
  radio): calls for any marines with a tech, coordinates the cell-block
  extraction, thanks Falcon and sends them on. Terse, urgent, grateful. See
  [Lieutenant Rose](#lieutenant-rose).
- **Private Meakim** (`fox marine 2`, 7, conversation 129 Hz): introduces
  himself and Pappas with a crack about the prison as a resort
  (`vo_fox2_meakimpap`); lost their tech three hours earlier. Low and wry.
  [His brief](#private-meakim) is below.
- **Private Pappas** (`fox marine 3`, 5, conversation 122 Hz): hands Dekard
  the Strogg incendiary weapon and admits the medlabs next door make him
  nervous (`vo_fox3_makesnerv`).
- **Fox marine 4** (4): Rose's runner.
- **Fox marine 5** (14): the hard case who goes down with Mitchell in m05.
  He mocks Mitchell's nerves and tells everyone to shut up
  (`vo_fox5_whatmatt`, `vo_fox5_saidshutp`), and his conversation voice is the
  lowest measured in the expansion, 112 Hz. Contemptuous, flat, tough.
- **Private Hoff** (`insane marine 1`): a prisoner who only mumbles.

#### Lieutenant Rose

**Who.** Fox squad's commanding officer. He is never placed in m04: Meakim
(`sq2_marine_2`) and Pappas (`sq2_marine_3`) are his men at the conveyors,
Fox marine 4 is his runner at cell block 1, and Rose himself is only a voice
on `$prison1_radiochatter`. His squad has been inside for hours and lost its
tech three hours before Falcon arrives (`vo_fox2_welosttech`). Nothing in the
content gives his sex; the alpha recorded a man (below), and openQ4 keeps him
one.

**Arc.** His open call for any marines with a tech brings Falcon to the
prison's Fox squad (`vo_fox1_thisisrose`); he answers Darnell that Fox is
split in two and both halves need help (`vo_fox1_rogfalcsplit`). When Meakim
reports the conveyors stopped, Rose sends Falcon on to his cell block
(`vo_fox1_pointdir`). Fox marine 4 tells him Falcon's tech is on the cells and
he moves his extraction team in (`vo_fox1_copymovein`). When the last cell
opens he reports the extraction done, thanks Falcon and sends them back to
their own objective (`vo_fox1_extractcomp`, `vo_fox1_thanksfalc`). Later he
agrees to recover the marine Falcon finds in no state to fight
(`vo_fox1_roggetout`, answering `vo_darn_foxsquad`). Four lines the alpha
plays nowhere: two calls for Falcon to hurry (`vo_fox1_whereareyou`,
`vo_fox1_falcdouble`) and two shouts for cover under attack
(`vo_fox1_keepsquiboffa`, `vo_fox1_damcover`). openQ4 places them, with six
lines of its own in his voice
([M04: Lieutenant Rose's radio](awakening-missions.md#m04-lieutenant-roses-radio--30-november-2026)).

**Personality and speech.** Radio procedure, compressed: call sign, situation,
request, out. No small talk and no jokes; impatience when Falcon is slow, and
the one warm moment is a short, plain thanks before he hands Falcon back to its
mission. He calls the Strogg "squibs" like the rest of the marines.

**Voice.** In the alpha, a man: his calm, clipped lines sit at 136-181 Hz
(`vo_fox1_roggetout`, `vo_fox1_pointdir`, `vo_fox1_copymovein`), his calls for
help are raised to 233-240 Hz, and his shouts reach 316-329 Hz
(`vo_fox1_damcover`, `vo_fox1_keepsquiboffa`, `vo_fox1_extractcomp`), at 4-5
words a second. His third formant (about 2.45-2.6 kHz) matches Meakim's and
Pappas's, not Vansen's (2.8-3 kHz). He is the second lieutenant on Falcon's
radio, so he must not sound like Markswell: where Markswell is a warm, even
baritone who briefs in complete sentences, Rose is a hoarse, strained tenor,
pushed up by hours under fire, fast and clipped. Higher and rougher than Meakim
(129 Hz, wry) and nothing like Darnell's swagger. Decided and shipped
(30 November 2026): openQ4's designed voice on all 11 lines and six openQ4
originals, every one through the `radio` preset; profile, settings and
placement in [Rose re-voiced](voice-generation-breakdown.md#rose-re-voiced).

#### Private Meakim

**Identity.** Private Meakim of Fox squad: map entity `sq2_marine_2` in m04
(`char_marine_prison1`, which inherits `char_q4x_marine` and the shared
`char_marine_prison1_dialog`), `npc_name` "PVT Meakim". No persona and the
default marine head; retail's `char_marine` gives him no voice set of his own,
so he has no pain, death or combat calls in the alpha.

**Scene.** Fox reached the prison block through the ceiling crawlspaces
(`vo_fox2_okviacrawl`) and have sat without their tech for three hours
(`vo_fox2_welosttech`, `vo_fox2_roughrider`). He greets Falcon with relief
and gets straight to the job (`vo_fox2_youshutdwn`), approves when Tak stops
the conveyors (`vo_fox2_excellent`), reports to Lieutenant Rose on his wrist
com (`vo_fox2_ltrosedone`) and points Falcon on. He is scripted from his
crouched wait until Pappas locks the door behind Falcon and both are removed.

**Personality.** A rank-and-file marine making the best of a bad few hours:
the prison is a "sweet little resort" (`vo_fox2_meakimpap`), and the jokes
are how he copes. Practical underneath: his first words to Falcon are the
plan. He uses "Sarge" and "Falcon", and, as Fox's marines do, "Squibs".

**How he talks.** Quick, casual, conversational: 4.3-4.9 words per second,
the fastest of Fox, in plain working sentences. Dry rather than loud.

**The alpha's take.** Conversation at 129 Hz (122-151 across his lines),
exposition 151 Hz; level and unhurried in feeling despite the pace.

**Voice direction.** Low, husky, quiet and quick; deadpan gallows humour with
a smile in it, never panicked and never shouting unless hurt. Apart from
Darnell (loud, chesty swagger), Navajas (formal, flat) and Razor 16's Garrett
(warm, slow, Southern) by being low-key, mumbled and fast. Generated at 0.5
stability for the wry lines.

**What the game asks of him.** Beyond his seven recorded lines: his talk
replies are reached as busy replies (his class says `talks 0`, and a
scripted marine answers as busy anyway), friendly fire (`lipsync_checkfire`)
and pain from the player's splash damage (`lipsync_pain`, spoken by the pain
animations). openQ4 adds a fourth busy reply, three friendly-fire calls and
three pain sounds in his voice (`vo_fox2_enjoyview`, `vo_fox2_watchfire`,
`vo_fox2_lookasquib`, `vo_fox2_threehours`, `vo_fox2_pain1`-`3`). He never
fights or dies, so the rest of a combat set would be heard by nobody.

**Voice.** Re-voiced on 30 November 2026 with a voice the user designed from
this brief; see [Meakim re-voiced](voice-generation-breakdown.md#meakim-re-voiced).

### Viper squad (m05)

Survivors of a squad sent for pre-Stroggified marines.

- **Private Burleson** (`viper marine 1`, 13): radios for a medic, then
  greets Falcon with relief; gallows humour about killing Squibs for hours and
  about the "eggheads" finally getting something right (`vo_viper1_egghead`).
  Upbeat and battered.
- **Private Stark** (`viper marine 2`, 11): Viper's injured tech. Once
  patched up he extends the bridge and adds a flame mode to Dekard's napalm
  launcher; he is wistful that one EMP would have meant shore leave
  (`vo_viper2_thinkshore`). Practical, tired, kind.

### Atlas, Hades and the dropship (m01)

- **Kimball** (`atlas marine 1`) and the walker crews (`atlas marine 2` to
  `6`): Atlas's walker force being destroyed by turrets; radio calls, a
  wounded man, and a tech survivor who sends Falcon on to the last walkers
  with a crude word for the spider-legged Strogg (`vo_atlas6_youfalcsq`).
  Their names (Kyle, George, Conner, Kenny, Carter, Steve) appear only above
  their heads, and do not agree with the radio: the first calls himself
  Kimball (`vo_atlas1_kimballk`) under the label "PVT Kyle".
- **Hades infantry** (`hades marine 1`, `2`): combat bravado and complaints
  that command sent too few troops (`vo_hades2_cmdsenden`).
- **Atkins**: in the dropship, he tells a squadmate to relax, scoffs at the
  promised minimal resistance as the fire starts, and dies
  (`vo_atkins_rlxman`, `vo_atkins_minres`). His calm line sits at 125 Hz.
- **Townsend**: calls the deck to attention for Markswell, and dies.

### The Hannibal's crew (m06)

The MCC is the expansion's ensemble piece: some fifty crew, who mostly answer
when the player talks to them.

- **General Harper** (written "Harper/Davenport"; 4 lines, 162 Hz, long
  speeches): commends Falcon for Strauss and the data and announces the
  strike on the Core, with Kain's Strogg body as the way in
  (`vo_harp_falcsqcom` to `vo_harp_accorddata`). Formal, ceremonial.
- **General Cloud** (2): rarely seen below decks, escorted by guards; the
  Nexus assault cannot fail again. Grave, terse.
- **Renner** (5): the command centre's busy radio officer; brush-offs and the
  position query to the pinned-down marines.
- **First Sergeant Belica** (2): the armourer, who issues the squad's
  weapons, with an extended clip for the freeze cannon, and is then killed
  (`vo_belica_sirgun`). Cheerful, proud of the work.
- **Tech Martel** (6, 134 Hz, 5.8 words per second): a maintenance tech
  grumbling about an old ship and wanting a modern one. Fast, put-upon.
- **Eiserloh and Fowler** (7, 3): finishing the perimeter defence checks;
  Eiserloh suspects Fowler of fibbing about a coil switch
  (`vo_brian_lying`).
- **Sci-Tech**: Nix, Berger and Schuch marvel at the data and the Strogg's
  history: a people once much like humans who tried to engineer themselves
  into perfection, and a decades-long civil war between engineered and
  unengineered Strogg (`vo_nix_itseemstrgg`, `vo_schuch_planetravag`,
  `vo_schuch_geneteng`). Flannagan and Ketcherside argue over running the
  decryption across every workstation (`vo_flan_data1` to `vo_ketch_data4`).
  Luch and Holdorf wonder what hardware Kain now carries. Drs Ludwig and
  Coreman discuss Stroggification, and three more doctors examine a dead
  Strogg and argue whether Kain might turn. Eager, academic voices: the
  contrast with the marines.
- **The Kain talk.** The ship's marines disagree about Kane's return:
  Trabbold and Showers distrust him and want a word with him; Yoshida cannot
  believe he walks free, and Dekard puts him in his place (`vo_7_6_2` to
  `vo_7_6_6`); Franklin and Munro puzzle over General Cloud's escort; Inglis,
  green, asks who Falcon squad are, and McCaughey slaps him down
  (`vo_mccaugh_shutinglis`).
- **The rest of the deck**: Mustaine, a first sergeant out to make the Strogg
  pay for three lost squadmates; Scott, Banks and McKenzie (McKenzie admires
  Dekard); Morgan, who warns the speeders are untested; Naymushin, Weldon and
  McNutt; Mason and Russell in the engineering fight; Smith, Richardson,
  Hughes, Bennette and Graves at doors and desks; guards; a sleeper begging
  for rest; a marine watching the news.
- **Placeholders.** The `+use` replies of Williams, Stienberg, Johnson,
  Cordes and McNutt are writers' notes to find a suitable Raven line, and
  Donaldson's name the retail lines to borrow; their captions all read "Yes
  sir". McNutt also has two real recorded lines.

### The m01 draft (no recordings)

`scripts/maps/m04_stranarus_trench_vo.script` is an early trench mission, when
the squad was Viper squad (129 lines; see the
[register](awakening-missing-voice-lines.md#not-placed-no-scene-in-the-shipped-mission-100)).
Besides Markswell, Tak, Darnell and one line of Dekard's, it has:

- **Trager** (8 lines; `persona_q4x_trager_pfc`): a demolitions man laying
  three charges under fire and teasing his guards as "girls"
  (`vo_4_9_10`). Cocky, then frantic.
- **Marines 1 to 12**: the battle radio (29 lines, placed and waiting for
  audio) and face-to-face lines in scenes the maps lack. Their writing gives
  each a temperament: marine 1 defiant to suicide (`vo_4_2_2_19`), marine 4
  starstruck by Dekard, marine 6 the officer who sent the demolition team,
  marine 10 shaken.
  [The breakdown](voice-generation-breakdown.md#awakening-m01-battle-radio-29-clips-1466-characters)
  lists the voice for each.
- **Dodson and Barrington**, named only.

## Voices that are not characters

| Voice | Where | Lines | What it is | Measured |
| --- | --- | --- | --- | --- |
| The MCC announcer | m01 (Hannibal departures), m06 | 28, recorded | The Hannibal's ship computer: system status, alarms, the self-destruct | 186 Hz across only 2.1 semitones, 2.6-3.2 words per second: monotone by design. Its gender is not settled by pitch alone; listen. |
| GOC | m01-m03 | 4, recorded | Ground Operations Command on the radio | Radio-processed |
| Falcon's targeting computer | m03 | 2 | The gunship's weapons computer | |
| Pilots | m01 (Razor 16), m03 (Eagle 23, Eagle 15, Raven 8) | 9 | Other ships' pilots, mostly as they go down | One take is a Wilhelm scream (`vo_w_scream`) |
| The news | m06 | 3 | A news reader: radiation at the Earth clean-up sites in New Berlin | |
| Screaming marines | m05 | 12 | Prisoners in processing, begging | |
| Battle radio | m06, m07 | about 60 | Anonymous marines defending the MCC and the race convoy; m06 also replays some of retail Quake 4's own MCC battle lines (`vo_2_2_10_*`) | |

## Heard of, never heard

- **Kane (Kain)**, retail's hero: talked about on the MCC; kills the Makron
  off screen in m08.
- **The Makron**: the one that falls and the one that rises; silent here.
- **The Pain Lord**: a creature with sounds, not lines.

## Continuity notes for new lines

- **Kain or Kane.** m06 and m08 write "Kain"; Strauss's line writes "Kane",
  retail's spelling. They are the same man, and the name sounds the same
  either way.
- **Darnell's rank.** PFC in his persona, corporal in the dialogue.
- **Dekard, not Deckard**, though one line spells it the other way
  (`vo_darn_justlikeold`).
- **"Squibs"** belongs to the marines: Darnell, Markswell, the Fox, Viper and
  Hades marines and the MCC crew use it. Tak, Navajas, Mitchell and Strauss
  never do.
- **Names that do not agree**: Razor 16's Gray and Garrett, and Atlas's
  Kimball (above). New lines should give each name one voice.
- **Viper squad** is the player's squad in the m01 draft; in the shipped game
  it is Burleson and Stark's.
- **The Patton.** Falcon deployed from the Patton (`vo_marks_ateastman`) and
  the finale ends aboard it, while retail Quake 4's marines report the
  U.S.S. Patton lost. The content never reconciles the two.
- **Speaker labels that mislead.** Some writers' functions carry another
  character's prefix: `vo_nava_shutupnav` is Darnell's, and
  `vo_tak_theybothdest` and `vo_tak_itdest` are Navajas's. Go by the comment
  and the sound description, not the ID.
