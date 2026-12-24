# Christmas LEDs 2026 — Game design and implementation brief

**Version:** 0.46 — vocabulary previews and reveal timing

**Date:** 2026-12-13

**Status:** M1 and two-player M2 tested on the tree. Show, Lesson and Vocabulary are implemented. M3a playback has been verified on the Pi with synthetic audio and simulated LEDs. Production recordings and verification on the tree are pending.

**Intended repository location:** `LED_controller/docs/Christmas2026.md`

This document captures the design discussion for the 2026 Christmas tree activity and the starting point for development. It distinguishes the design from the implementation findings recorded in section 7. Items marked **Agreed** express current design decisions; **Proposed** items are starting points to test; **Open** items require further discussion or measurements. Do not silently promote proposals to requirements.

## 1. Purpose and design rationale

The Christmas tree has an individually addressable LED chain controlled by a Raspberry Pi. Each year a new activity has ultimately revealed a clue leading to a hidden present or presents. This year's activity combines a cooperative musical exercise with learning a small visual language and interpreting a location riddle.

The tree is the primary shared display, not a peripheral effect of a browser game. Phones replace wired game controllers and serve as input devices and reference aids. The activity must be enjoyable for a mixed group of players, including people with no musical training.

### Lessons from previous years (reported by the owner)

- **Shooter:** difficult to follow because the chain wraps around the tree, no viewpoint reveals the entire playing field, and abstract layers were not visibly represented. Missing sound cues made understanding events harder.
- **Rhythm'n'Dance:** worked better than its apparent complexity suggests. A catchy soundtrack helped sustain enjoyment through imperfect attempts; tasks were intended not to require seeing the entire chain.
- **Match 3 / Zuma / Bejewelled:** successful cooperative roles and music, but even here players often lost track of their own position on the chain.
- **Painter:** intended as a relaxing optional activity rather than a game. Large changes to the chain were particularly clear. Participation was limited; possible contributors include interface complexity, lack of an anticipated reward, and the difference between the phone's sRGB representation and the actual LED colour gamut. The relative importance of these causes is unknown.

### Agreed design principles

1. Most of the time the whole chain displays the same colour. Any visible section of the tree should convey the relevant visual information.
2. Do not require finding or tracking an individual LED, cursor, or spatial playing field.
3. Sound is an integral part of interaction and enjoyment, not merely a success/failure effect.
4. Use only colour distinctions validated on the real tree; screen colours are reference labels, not a calibrated simulation.
5. The group should have reasons to communicate, help one another, and share discoveries. Individual musical expertise is not required of every player.
6. The game itself must not depend on entering a final password or receiving online verification of the hiding place. Physical exploration is the conclusion; a wrong first guess is acceptable.
7. Preserve existing games and effects. Avoid unrelated refactoring unless needed and explicitly agreed.

## 2. Overall activity

**Agreed:** The tree has a secret message expressed in a small vocabulary of visual concept signs. When the tree is idle, players can ask it to **Show** the message or start a **Lesson** to learn a new word. The meaning of the complete message is never automatically translated by the game.

The group learns words by successfully reproducing short musical phrases. Each successful lesson reveals one previously unknown word. Everyone can consult a shared **Vocabulary** tab on their phones. They decide when they know enough to investigate a possible hiding place.

| Action | Tree / audio response | Phone behavior |
|---|---|---|
| Join | No interruption to current activity | Identify player and show assigned musical colour/pitch when available |
| Show | Transmit the clue as visual word signs with optional Entish pronunciations | Request display and consult vocabulary |
| Lesson | Demonstrate a musical phrase, accept a cooperative reply, evaluate it, and reveal one word on success | All participants contribute using their assigned controls |
| Vocabulary | No change to tree by default | Display all words already learned by the group |

**Agreed:** Showing is not gated by musical success; players can revisit the clue as often as useful. A lesson rewards new information rather than access to the clue itself. No mandatory order of learning is required. The group may leave to search before all words have been learned.

**Agreed:** A successful lesson draws uniformly at random from the unlearned words used in any personal clue. Words shared by several clues enter the pool once. Revealed words join the shared Vocabulary and leave the draw pool.

**Proposed:** Allow one active tree activity at a time and return an explicit busy status for competing requests. On failure, allow another demonstration and retry. Once all words are learned, the Lesson button is disabled. Show and Vocabulary remain available.

The approximate desired experience is a social Christmas activity potentially lasting around half an hour, not a rigid timed game. Actual duration will depend on the music, retries, repeated readings and discussion. There is no countdown to the physical search.

## 3. Visual language and secret message

### 3.1 Meaning

**Agreed:** Use concept signs rather than an alphabet for the main activity. The sign for a word is consistent; the final combination of words is a cryptic clue or rebus, not necessarily a grammatical sentence. The small-language inspiration is Toki Pona, not an attempt to implement its actual vocabulary or grammar.

The sign meanings should be taught explicitly using spoken Czech glosses. The interpretation of the resulting message can be imaginative and ambiguous, using the group's knowledge of the house and surroundings. Distinguish reliable decoding from open-ended interpretation. Do not give away the intended interpretation during vocabulary teaching.

**Non-secret illustrative example:** `OLD + HOUSE / SMALL + WATER + INSIDE` might evoke a particular place or object in a familiar setting. This is only an illustration of grouping and associations, not an actual clue. An actual clue may consist of several descriptive clusters, with a pause between them; no words for PRESENT or IS are necessary when the overall purpose is already known.

### 3.2 Encoding

**Agreed:** Each word has an unordered pair of colour names. The `[colours]` section maps those names to RGB values. Each vocabulary entry refers to its two colour names and the recording of its spoken gloss. The language palette is chosen separately from the rhythm palette. Approximately six distinguishable language colours give up to 21 distinct unordered pairs.

A mixed pair is displayed as alternating blocks along the LED chain, with both colours visible at once. A repeated colour fills the entire chain. Every sign is displayed for the same duration.

**Open:** exact colours, RGB values, brightness, block length, sign duration, dark gaps, phrase boundaries, and whether a whole message loops or plays once per request. Test the blocks from ordinary viewing positions on the tree. The controller owns sign timing.


### 3.3 Word revelation

**Agreed:** On successful performance, choose one previously unrevealed word, display its sign and speak its meaning. Add the sign and gloss to the vocabulary available to all clients. Use a distinct, calm presentation so the transition from music to language is apparent.

The success cue and musical reward finish before the word ceremony starts. The tree waits 3 seconds, plays the prerecorded “And your word is…” announcement, then waits another 1.5 seconds. The sign appears as its Entish pronunciation begins. The Czech gloss follows immediately with the same sign still visible. With Entish disabled, the gloss begins as the sign appears. When the gloss finishes playing, the word becomes available in the shared **Vocabulary** and two overlapping waves of brightness travel along the chain for 4 seconds. The alternating colour blocks stay in place. The tree holds the last wave pattern as it fades to darkness over 1 second. If players switch sources before the gloss finishes, the word remains available to reveal in a future lesson.

Set the announcement and timing in `[reveal]` in [vocabulary.ini](../animal_talk/vocabulary.ini). The WAV path is relative to that INI. With `wav` omitted, the ceremony uses the configured pauses and proceeds to the sign in silence. The WAV and the spoken gloss each play for their recorded length. Each timing setting accepts integers from 0 to 60000 milliseconds.

| Setting in `[reveal]` | Default | Meaning |
|---|---:|---|
| `wav` | | Optional prerecorded announcement |
| `announcement_wait_ms` | 3000 | Pause after the musical reward |
| `sign_wait_ms` | 1500 | Pause after the announcement and before the sign and gloss |
| `wave_ms` | 4000 | Duration of the travelling brightness waves after the gloss |
| `fade_ms` | 1000 | Duration of the final fade to darkness |

#### Entish speech

The optional `[entish]` section in [vocabulary.ini](../animal_talk/vocabulary.ini) sets a `directory` and maps the colour names in `[colours]` to syllable numbers from 1 to 6. The directory is relative to that INI. Map both colours of each vocabulary word. Grouping markers are silent and their colours need a mapping only when a word also uses them.

The six syllables yield 21 unordered pairs. The controller sorts each word’s two numbers and plays `whale_<lower>_<higher>.wav` from the directory. For example, 5 and 2 use `whale_2_5.wav`, and a solid sign on syllable 2 uses `whale_2_2.wav`. Each recording is a single prepared WAV.

During **Show**, each word’s sign and its pronunciation start together. The sign remains visible for the longer of `sign_ms` and the WAV’s duration. The existing within-clue and between-part gaps separate the signs. Show uses the same pronunciation for learned and unlearned words. The tree speaks Czech only during the ceremony. When `[entish]` is omitted, clues are silent and the ceremony proceeds directly to the Czech gloss.

Deploy the whale recordings privately. Public redistribution requires confirming the applicable licences and satisfying their attribution requirements.

### 3.4 Vocabulary reference

**Agreed:** All phones share the same revealed vocabulary, including for someone joining later. Each learned word has two colour swatches, including words with a repeated colour. While the tree is idle, tap a vocabulary entry to display its sign on the tree. No automatic translation of the clue or online answer checker.

**Proposed:** Show two swatches, colour names or stable palette identifiers, and the Czech gloss. For a solid sign show its single-colour equivalent clearly. A replay of an individual sign when idle could help calibrate what the real tree looks like; avoid interrupting active lessons or clue transmissions. Do not rely on exact phone/LED colour matching.

### 3.5 Secret data and public source code

Both repositories are public. This is a family game, not a requirement for adversarial cryptographic security.

## 4. Musical lesson

### 4.1 Player identity and cooperation

**Agreed:** Each participant owns one unique **(colour, pitch)** pair in a lesson. Colour and pitch are not redundant identifiers: several players may share a colour, and several may share a pitch, but no two active players share the identical pair. For example:

| Player | Colour | Pitch |
|---|---|---|
| A | Blue | C5 |
| B | Blue | G5 |
| C | Red | C5 |
| D | Red | G5 |

These colours/pitches illustrate the mechanic, not the final palette or musical range. The number of possible identities is the product of the colour and pitch counts. Approximately four rhythm colours is a candidate palette, not a fixed player limit.

The tree demonstrates a short melody with a whole-tree colour accompanying every lead note. The group reproduces the sequence of colour/pitch pairs and their timing. Every participating player must have a part. Someone with a good musical ear can explain who plays which note to someone who relies primarily on colour. This interaction is intentional; do not make every identity independently distinguishable by colour, pitch, instrument, or a displayed answer. The phones may identify their owner's pair and allow hearing it for orientation, but must not present a scrolling score or next-note prompt that solves the exercise for them.

**Proposed:** Use roughly half a dozen events for an introductory phrase, longer phrases as needed for larger groups. Prefer stable assignments across lessons where musical material permits, or explain and audition new assignments before a lesson. The requesting player may have an additional coordination role (e.g. initiating a replay or confirming readiness) while still playing their own notes. Do not make a conductor-only player sit out.

**Agreed:** Plan for 3–6 players.

**Open:** late joining and disconnection policy and persistence of assignments between phrases.

### 4.2 Lesson phases

1. **Prepare:** freeze the participant set for the attempt, allocate pairs, select a suitable musical phrase. Let players learn/preview their own sound and colour.
2. **Demonstrate:** play the backing with the scored Dave Choir notes and their coloured sequence on the entire tree.
3. **Plan / count in:** allow the group to discuss their parts. A clear musical count-in marks the reply.
4. **Reply:** play the same backing. Player taps trigger Dave Choir notes and the corresponding tree colours. All players contribute to the one shared performance.
5. **Evaluate:** judge the sequence and timing (and durations if they become part of the player task). Let the final notes release naturally and leave about 500 ms after the end of the reply before the feedback jingle. If a tail is still releasing at that point, let it finish first. On failure, play the failure jingle and allow retry.
6. **Reward:** after the success jingle, replay the same excerpt with the backing and the original recorded singing mixed together. The game advances to Reveal when this playback ends.
7. **Reveal:** display and speak a previously unknown concept, update shared vocabulary, then return to idle.

Phases and progress are owned by the controller. The exact sequence of readiness confirmations, replay and count-in controls remains proposed. Prefer clear beginnings/endings, a forgiving introduction, and no loss of learned words on failure.

### 4.3 Musical material

**Agreed direction:** A fuller, appealing backing track supplies percussion, bass, harmony and musical character; the players supply the main voice, in the spirit of playing along with a backing track. Keep the lead audible and recognizably separate from accompaniment. Use one consistent, full lead timbre rather than different instruments for different players: the mixed-instrument prototype sounded cacophonous to the owner, and the original soft jingle lacked body. A fuller synth was preferred over piano in the earlier comparison, but still sounded somewhat artificial. Subsequent experiments with extracted singing samples, synthetic and sampled Hang, and a sampled choir led to the decision below.

**Agreed (2026-12-07):** Use David Hilowitz's Dave Choir, with the *ah* and *oh* layers combined, as the common musical voice of the tree. Use the original written melodic register as the starting point: the higher/original written octave of the slow trial song was preferred to its recorded male singer's octave, and the original written register of the faster trial song was preferred to an octave-up version. Keep pitch assignments tied to the actual notes in each lesson, not to the singer's vocal register.

**Agreed:** Use natural overlapping release tails, rather than a hard cutoff at each new note or a fade that is forced to finish within the note's allotted duration. The family auditioned all three approaches over the same recorded accompaniment: the single-voice version was easier to follow, but the overlapping version was ultimately preferred for its musical quality. Preserve this distinction between musical legibility and richness when tuning the envelopes. The melody itself remains monophonic; the mixer must be polyphonic to reproduce its acoustic tails. See section 6.3.1.

Use short excerpts from existing music and/or original material, with offline preparation. Familiar tunes may be recognizable even to people who cannot identify pitches by name. Jingle Bells, Ode to Joy and traditional Christmas melodies remain candidates. Jan Valta's recorded instrumental arrangements have provided a much stronger basis for the listening tests than synthesized accompaniment; use the actual backing stems where available and authorized, without resynthesizing or changing their tempo merely to fit a MIDI export. The final repertoire, excerpt boundaries, any ornament simplifications and treatment of whistled passages remain open. Use public-domain compositions, appropriately licensed material or original recordings with permission. Keep unreleased music and any samples without redistribution permission out of the public repositories; this is separate from the family's relaxed approach to clue secrecy (section 3.5).

**Agreed:** Define melodies and timings offline. Choose excerpts with enough pitch variety for their players. If an excerpt has fewer note events than joined players, randomly select players up to the number of events. The controller assigns the pads and colours at the start of the lesson. A pitch change requires a colour change. The two halves of a split pad and two pads sharing a pitch also require different colours. Consecutive repetitions on the same pad can keep its colour.

A round needs at least half as many distinct pitches as players, rounded up, and at most twice as many. Each player and each assigned pad needs a turn. A pitch can be shared by two players if it occurs at least twice. Select another phrase when the available colours and turns cannot satisfy the lesson rules.

### 4.4 Lighting and note length

**Agreed:** The authored lead melody is monophonic. Each lead note has an onset and musical duration. The LEDs show the assigned colour, then go dark for a short interval at the end of the gate. This separates consecutive notes on the same pad. The chain is also dark during rests.

Set the separator in `[display]` as `note_gap_ms` in `vocabulary.ini`. The sample uses 40 ms. The controller caps the gap at one quarter of each note's gate, so short notes retain at least three quarters of their illumination. Set zero for continuous illumination up to note-off. Use tree measurements to tune what players can see.

**Agreed:** In a response, a tap plays its assigned pitch and shows its colour. A matched tap uses the written duration of the matched event, measured from the actual playback onset. An extra or incorrect tap uses the closest score event's duration that its sample can sustain, or one beat if there is no suitable event. The newest note controls the LEDs through its visual cutoff, even when it plays past the backing excerpt. The audio gate and its release use their own timing.

### 4.5 Scoring and latency

**Agreed intent:** Preserve the sequence and rhythm without turning a family activity into a precision test. Give clear feedback, allow retries, keep the backing pleasant during imperfect attempts. A network delay must not appear as an unexplained player error.

A performance can succeed on timing or on sequence.

- **Timing success** requires every expected note to match within the current timing tolerance. Additional taps are allowed.
- **Sequence success** requires the recorded taps to match the expected colour and pitch pairs in arrival order, with exactly one tap for each expected note. At least 75% of the notes must match within the current timing tolerance, checked as `matched * 4 >= expected * 3`.

Both rules trigger the same musical reward and word revelation. Sequence comparison uses the accepted taps shown in the feedback timeline. The existing matcher supplies the timing counts, so a sequence can pass while the report still shows timing misses and unmatched taps. **Super tap** can also advance the attempt to the reward.

**Proposed:** Immediate local controller triggering is the initial baseline; evaluate quantization only if needed. Quantization can improve musical alignment but may delay feedback or obscure mistakes. Judge events against the central score clock; do not assume phone clocks are synchronized. If client event timestamps are later used, define clock offset and trust/validation explicitly. No hard real-time guarantee is implied by using a Pi or Wi-Fi.

## 5. Phone interface and shared state

**Agreed:** Browser-based phone controls replace the wired controllers. Each player gets a simple large input pad representing their colour and pitch. The group watches the tree, listens and talks; the phone is not the playing field. Provide Show, Lesson and Vocabulary functions. Keep the game usable by people who join without musical knowledge.

**Proposed interface:** join with a stable per-session identity; a large pad labelled with its pitch (or low/high for a two-pitch exercise) and colour; a way to audition the pair before play; obvious phase/ready/busy/retry status; shared vocabulary view. Use brief acknowledgments for connection/input where useful, without turning the phone into a competing game display. No live next-note sequence, automatic deciphering, or final answer field.

**Proposed state ownership:** The controller is authoritative for active phase, player assignments, input acceptance, score, revealed vocabulary and game completion state. The Python server exposes/relays state to browsers, rather than maintaining an independent unconfirmed version of the game. Use session identities rather than assuming IP addresses uniquely identify players. Make accepted/rejected/busy outcomes visible; a published transport message is not proof of an applied command. Reconnecting clients should be able to recover the current authoritative state and vocabulary. Exact transport/API and restart/persistence behavior are open.

## 6. Technical architecture

### 6.1 Existing environment

Public repositories:

- `https://github.com/Elwetana/LED_controller` — C controller for Raspberry Pi, WS281x LED output, active source abstraction (`BasicSource`), existing effects/games, fake LED facility, existing audio and timing code.
- `https://github.com/Elwetana/LED_programs` — Python HTTP server, browser HTML/JavaScript controls, existing editor/prototyping tools, communication with the controller using ZeroMQ.

Local Windows checkouts reported by the owner:

- `D:\code\C++\filter_test\LED_controller`
- `D:\code\Python\LEDs\LED_programs`

Visual Studio remains the owner's IDE. The current local checkouts, current Pi model, OS/audio output, and any uncommitted changes have not yet been inspected as part of this design. Public source review established the broad architecture, but not the exact audio capabilities or current local state.

### 6.2 Proposed integration

- Implement a new C source compatible with the existing source manager and lifecycle. Keep phase/score/timing/LED rendering in the controller.
- The M3a SoundPlayer mixes backing, ordinary effects and independently releasing notes on the same thread and output timeline. Earlier games retain ordinary effect replacement.
- Python serves the phone interface and relays input/state; browsers send controls, not audio or frame data. All shared sound comes from the Pi's sound output.
- Define the C/Python protocol jointly across the two repositories. Prefer an explicit outcome/state mechanism for significant operations; preserve existing protocols and games where feasible. Decide whether to extend or supplement the existing ZeroMQ transport based on inspection and latency tests.
- Keep game state and reset semantics explicit in the new source. Avoid unsafe parsing, unit ambiguities, unsynchronized shared Python state and cross-thread ownership of ZeroMQ sockets. These were concerns in the earlier architectural review, not instructions to rewrite the old system wholesale.

### 6.3 Audio assets and playback

**Agreed approach:** Prepare the score, lead samples and recordings offline. On the Pi, schedule and mix the recordings and note samples. The demonstration and reply share the lesson excerpt. The success reward can use a separate excerpt.

**Proposed challenge package:**

| Asset | Contents |
|---|---|
| `backing.wav` | Accompaniment without lead |
| `vocal.wav` | Isolated original singing, aligned to the backing WAV and used during the reward |
| Note sample library | One sustained, preprocessed PCM recording per pitch in the common lead timbre, reusable at different tempos and note durations; attack/release applied at runtime |
| Score/round configuration | Lead pitch, onset, duration, tempo/count-in, aligned backing and vocal WAVs, and excerpt boundaries for the lesson and reward in `animal_talk/rounds.ini` |
| Voice/cue samples | Success/transition sounds and spoken vocabulary meanings, with secret content kept private |

Use one timeline for the score and both stems. MIDI and scores can provide lead pitch, onset and duration. The actual backing recording is authoritative for alignment. Validate the tempo map and initial offset against the recordings. In one trial the score and recording used 102 BPM while the MIDI export used 100 BPM, so the MIDI timing was adjusted to fit the backing. Correct transcription or alignment errors before extracting lesson excerpts. Define format, time units, sample rates, channel layout and headroom against the actual audio subsystem. At 44.1 kHz stereo 16-bit PCM, 10 seconds is about 1.76 MB.

#### 6.3.1 Polyphonic PCM sampler

**M3a implementation:** SoundPlayer queues notes with configurable attack, decay, sustain, release and gain. The controller schedules demonstration gates from the score and selects live response durations using the scoring match. The same renderer mixes each release after its gate and keeps the ordinary effects replaceable. The controller supplies a separate end frame for the displayed pad tag.

The tap reply includes `audio_scheduled` alongside the scoring result. A rejected audio schedule is logged by the controller and appears as a warning in the browser console. The timing match still determines the score.

**Agreed requirements:**

- Keep the backing track independent and uninterrupted while mixing multiple independently triggered note voices. Each voice must be able to continue its own release while later voices play, including retriggers of the same pitch.
- Apply a configurable note envelope at runtime. The score's note duration is the interval from note-on to note-off (including attack and any decay); release begins at note-off and is additional to that duration. Do not shorten the note to fit its release inside that interval, or terminate it just because another note begins. The LED timing follows the musical duration, not the audio tail.
- Use one reusable sustained PCM sample per pitch and apply its musical envelope at runtime. Combine the two Dave Choir vowel layers offline, including their SFZ tuning and relative level corrections. Preserve the chosen register and retain stereo when the audio path supports it. Open the WAVs and prime their caches during setup. Use the existing block cache initially and check playback with representative overlaps on the Pi.
- Keep ordinary effects on the same mixing path with their existing replacement behaviour. Only cues that request a musical envelope get independent releases. Let releases finish at a natural end, and clear the lesson's voices when it is explicitly cancelled, reset or exited.

**Initial envelope target:** 34 ms attack and 700 ms release, as used in the preferred overlapping audition. These are starting instrument parameters, not universal constants or a scoring tolerance. Dave Choir's supplied SFZ also declares a 500 ms decay and continuous looping; the audition used an approximate sampler rendering rather than a validated full SFZ implementation. A generic ADSR (attack, decay, sustain level, release) facility is preferred, with independently configurable values; match the preferred audition first and validate any fuller SFZ interpretation by listening. Release should start from the current envelope gain even for very short notes. Use sample-frame timing and smooth gain transitions to avoid clicks.

**Implementation details:**

- Sample: shared PCM clip and format information with the existing block cache.
- Voice: reference to a sample, playback frame position, gain, independent envelope state and scheduled note-off (if duration-controlled).
- Mixer: one mixing path for backing, ordinary effects and up to eight concurrently mixed notes. When they are all occupied, reuse the release nearest its end, or the oldest held note if none is releasing.
- Game code queues the note-on and note-off in audio frames with the instrument envelope. The mixer copies the cue and envelope and owns its release timing. The cached WAV must be long enough for the longest use of that pitch, including practice and release.
- No general MIDI engine, runtime SFZ parser, runtime pitch shifting or full synthesizer is required. The source recordings are several seconds long; looping can be deferred if the longest supported note plus release fits. Verify sample lengths and define the handling of longer notes before relying on that assumption.

**Open:** gain and headroom, release tuning, voice limits under heavy input, and audio/LED latency on the tree.

**Content deployment:** Keep the Dave Choir samples and isolated pitch renders out of Git. The owner will deploy them directly to the Pi. Keep unreleased stems and any other uncleared assets private. Public test fixtures can use original or separately licensed audio.

#### 6.3.2 Vocal reward

Each round declares a `backing` WAV and a `vocal` WAV. Relative paths start in the directory containing `rounds.ini`. Both files use the same timeline. The backing must cover the lesson excerpt from `start_ms` to `end_ms`, and both stems must cover the reward excerpt. Multiple rounds can share the same pair of recordings. The `[instrument]` section sets `attack_ms`, `decay_ms`, `sustain_percent`, `release_ms` and `gain_percent`.

The bundled configuration uses original synthetic placeholders for the note bank and vocal stem. Set `ANIMAL_TALK_ROUNDS` on the controller service to use a private rounds INI with the production stems and choir clips.

The demonstration combines the backing and the scored Dave Choir notes. In the reply the backing accompanies notes triggered by the players. On success, the controller plays the two recorded stems from the same source offset and on the same output frame, after the success jingle and before the word reveal. The reward playback has no generated choir notes or scoring.

Set `reward_start_ms` and `reward_end_ms` to select the reward excerpt. Each omitted boundary uses its corresponding lesson value. The boundaries are nonnegative integers in milliseconds on the source recordings, and the end must be strictly after the start. Note offsets, count-in and scoring still use the lesson excerpt. The word revelation ceremony's first pause begins at the audible end of the reward.

A round can set `reward_backing_gain_percent` and `reward_vocal_gain_percent` to balance the two stems during the reward. Both are integers from 0 to 400 and default to 100. Use 0 to mute a stem and values above 100 to boost it. For example, backing at 70 and vocal at 100 lowers the backing by about 3 dB relative to the vocal. The gain applies only during the reward.

The private repertoire uses these reward excerpts.

| Round | Lesson | `reward_start_ms` | `reward_end_ms` |
|---|---|---:|---:|
| 1 | Herbalist 2 | 12000 | 25000 |
| 2 | Blacksmith 1 | 1765 | 16471 |
| 3 | Herbalist 4 | 15000 | 25000 |
| 4 | Blacksmith 2 | 1765 | 16471 |
| 5 | Herbalist 1 | 6000 | 15000 |
| 6 | Blacksmith 3 | 1765 | 16471 |
| 7 | Herbalist 3 | 15000 | 25000 |
| 8 | Blacksmith 4 | 1765 | 16471 |
| 9 | Beorn 1 | 2000 | 14500 |
| 10 | Beorn 2 | 2000 | 14500 |
| 11 | Beorn 3 | 26000 | 42500 |
| 12 | Beorn 4 | 30000 | 42500 |

### 6.4 Timing model

**Proposed:** One authoritative clock on the Pi, ideally anchored to audio playback/sample position. Expected note events, scoring, count-ins and LED transitions use that timeline. Distinguish submitted audio samples from actual audible playback; device buffering and LED update latency may require measured compensation. Use monotonic time for elapsed intervals and explicit units. Avoid independent browser or Python rhythm timers. No beat detection is needed for an authored score.

End-to-end path: phone touch -> network/server relay -> controller input acceptance -> sample mixer -> audio output; LED output follows the relevant note/phase timing. Measure input-to-sound and input-to-light latency, jitter and audio/light alignment under concurrent input. Test the actual audio device and coexistence with LED output before choosing buffer sizes or changing audio libraries.

## 7. Implementation plan and verification

Do not begin with the complete game. First establish that the technical foundation feels good on the real tree. The following milestones are proposed, in order; their detailed implementation should follow inspection and agreement.

### M0 — Read-only investigation

- Check both repositories, their branches and working-tree status; do not discard existing changes.
- Trace `BasicSource` lifecycle, frame timing, source switching, sound API and playback/mixing backend, and existing rhythm-game timing.
- Trace browser -> Python -> ZeroMQ -> C command handling, including threading and confirmation/state facilities.
- Identify native build, Visual Studio/fake LED simulation and Pi build/deploy procedures.
- Establish Pi model, OS, audio device/output connection, LED update method and any constraints on concurrent audio/LED operation.
- Report findings and recommend a minimal implementation plan before editing code.

#### M0 findings, 2026-12-05

The tree controller is a Raspberry Pi 4 Model B Rev 1.1 running 32-bit Raspbian 11 Bullseye. ALSA lists the HiFiBerry DAC+ ADC for playback and capture under the card name used by the existing player. The active LED service runs 200 RGB LEDs on GPIO 12. The Python service listens on HTTP port 80 and publishes commands on ZeroMQ port 5556. The controller checkout on the Pi and the Windows checkout share commit `1aaaae8`. The Pi has SCons, GCC, ALSA, ZeroMQ, CZMQ, aubio and the WS281x library. Both Windows repositories contain existing local work.

The controller updates and renders the active BasicSource, then polls one legacy command per frame. Its default frame target is 20 ms. Rhythm'n'Dance uses elapsed monotonic time for song position. The ALSA player streams backing audio and mixes one effect at a time. A new effect replaces the previous effect. The threaded Python HTTP handlers share a publisher socket and acknowledge sending a message. The controller supplies no application acknowledgment on that path.

**Proposed M1 implementation:** Add a dedicated source with one short preloaded backing track and one shared lead voice. Each phone triggers its assigned pitch. Start by reusing the existing single-effect playback path. As a prototype policy, let the next accepted tap replace the sounding note and update the whole-tree colour while the backing continues. Keep the existing source-switching path. Give prototype commands a session ID and an explicit controller reply through a socket owned by one Python worker. Check joins, overlapping taps and source cleanup with the fake LEDs first. On the tree, measure touch-to-light and touch-to-sound delay and jitter, and check backing continuity and the dark separator. The hardware inspection was read-only. Physical audio/light alignment, perceived responsiveness and speaker output still need a live test.

### M1 — Interactive musical prototype (first coding milestone)

Play one prerecorded backing track on the Pi and allow two phones to trigger their assigned prerecorded notes on one shared lead voice, with whole-tree colour feedback. No lesson scoring, language, real clue or full game flow yet.

Acceptance/observations:

- Both phones can join and trigger their assigned notes; each accepted tap produces perceptible sound and corresponding full-tree colour.
- Backing continues under both players' inputs, including closely spaced or simultaneous presses; no obvious dropouts, clipping, or blocking of LED updates.
- Measure latency and jitter across multiple presses and both phones; report observed values, conditions and audio/LED alignment. No fabricated pass thresholds before measurement.
- Demonstrate a short note, longer note, adjacent colour changes, repeated colour separated by darkness, and a rest. Check these from several real viewing positions.
- Switch away/re-enter the prototype without stale notes or lingering audio. Existing modes still work.
- Assess with the owner whether the backed lead sounds convincing and the input feels responsive before extending the game.

#### M1 implementation

The `ANIMAL_TALK` source loads an eight-second, 120 BPM backing loop and two full-beat samples. The controller assigns C5 and blue to one session and G5 and red to the other. Each tap starts the single lead voice at the next audio frame the controller can submit and ends at the next beat boundary. A later tap replaces the voice without resetting the backing position. The whole tree follows the sounding voice and returns to dark during rests. ALSA devices can be selected with `ANIMAL_TALK_PCM`.

Open Animal Talk from the tree controls and start or join the mode. Leave releases the assignment. The HTTP adapter relays controller decisions over a loopback request/reply endpoint on port 5557. The placeholder tracks can be regenerated with `sound/animal_talk/render.ps1`. Visual Studio and the Pi build have been checked. The Pi integration test used the HiFiBerry and a simulated strip. Physical light alignment, listening and two-phone measurements remain for the tree session.

### M2 — Cooperative rhythm exercise

Implement score playback, player allocation, demonstration, count-in, response and evaluation. Use dummy rewards. Test with actual group sizes, including someone who cannot reliably identify pitch. Verify every player gets a note, shared-colour/pitch identities require cooperation, wrong inputs are perceptible, and retries are understandable. Validate timing thresholds against measured latency and musical playtests. Test reconnects, simultaneous requests and mode resets.

#### M2 implementation

In M2, each phone had one note and colour. Players could try their notes with the backing silent while waiting for the first demonstration, after a demonstration, and after a response. The player who started the minigame controlled the demonstration and response.

The demonstration and response both start with one bar of metronome ticks and use the same excerpt of the backing. The default round uses four ticks at 120 BPM and demonstrates C5, G5, C5, and a rest. The controller schedules the backing and cues in audio frames and ignores taps during the demonstration. During the response count-in, a tap counts if it matches an event within the same timing tolerance used during the backing. Timing is measured against the estimated audible sample position.

The default round uses a provisional 150 ms matching window around each expected onset. The browser console logs each scored tap and one report per round, with matched, missed, and extra notes. Matched taps include their signed error from the expected onset. Extra taps include the pitch and time from the start of the response backing. The round report retains the first 64 extra-tap details and counts all extras. There is no success threshold in this prototype. The two-player M2 flow has been tested on the tree.

The controller reads [rounds.ini](../animal_talk/rounds.ini) each time Animal Talk starts. Switch away and back to apply edits without rebuilding. In `[notes]`, map each pitch name to its WAV file. Relative paths for pitch and backing WAVs start in the directory containing `rounds.ini`. Each round sets the backing WAV, start and end within that WAV in milliseconds, timing tolerance in milliseconds, and BPM for the count-in and practice notes. A `note = C5, 500, 250` entry plays C5 for 250 milliseconds starting 500 milliseconds into the excerpt during a demonstration. In the response, a tap matched to that event plays C5 for the same 250 milliseconds starting when the tap is played. Each round can use its own set of notes. Keep the score events in chronological order, within the excerpt, and free of overlaps.

Rounds 1 and 2 use the first and second bars of the same WAV. The round report's `config_round` field identifies the selected definition, and the report includes its configured tolerance in milliseconds.

Each round requires `beats_per_bar`, the number of count-in beats from 1 to 16. Use 3 for 3/4. `bpm` is the tempo of the main beats. For a 6/8 tune counted in two, use 2 and give the BPM in dotted-quarter pulses.

Optional `ticks_per_beat` accepts 1 through 4 and defaults to 1. Both the demonstration and the response play one bar. The first tick in each beat uses the metronome sample at full gain, and the evenly spaced subdivisions use the same sample at 50% gain. The controller rounds each tick's position from the start of the bar in audio frames. The backing starts at the end of the bar for every subdivision setting.

The initial private repertoire settings are 4 ticks per beat for Herbalist, 2 for Blacksmith, and 4 for Beorn. These values can be tuned per round after listening on the tree.

If a previous note is still releasing when a player starts a demonstration or attempt, the count-in begins after that release finishes. Its duration, tick spacing and the score offsets stay the same.

Each round can declare an integer `difficulty` from 1 (easiest) to 5 (hardest). Omitted values default to 1. Older files may still contain `round` in `[animal_talk]`, which no longer controls selection.

### M3 — Language and integrated activity

Implement Show, Lesson, shared vocabulary, word reveal, and the private configuration boundary. Test with a dummy clue. Verify no premature reveal, no duplicate learned word, no lost shared state during ordinary reconnection, no overlapping incompatible tree activities, and no answer checker or automatic clue translation. Test the real palette/sign readability and phrase grouping on the tree. Decide persistence and reset behavior before deployment.

#### M3 implementation

**Show** transmits a clue once with visual signs and any configured Entish speech. Any joined player with a clue can request their own when idle. **Lesson** starts a music lesson. While the lesson is waiting, any joined player can play the demonstration, start an attempt, retry after a miss, change lessons, or end the lesson. The first valid playback request starts the action and concurrent requests get a busy response. The controller skips rounds that cannot give every selected player a turn with the available colours and at most two pads per person. The Lesson button is unavailable when no round fits.

Starting a lesson chooses the easiest compatible round that the group has yet to complete, using file order to break ties. Once the group has completed every compatible round, lessons can repeat in the same difficulty order. Failures do not advance progression. Completed round IDs are saved with the shared vocabulary and have the same expiry and reset behaviour.

**Different lesson** is available between attempts when another round fits the joined players. It prefers rounds at or below the current difficulty among the alternatives the group has yet to try in that lesson session. Once it has exhausted the alternatives, the group can cycle through them again. Switching clears the previous attempt's report, makes a fresh choice of participants and pads, and restores the new round's configured tolerance. The group's vocabulary is preserved, and a word is revealed only through the usual success flow.

The controller assigns pads when the lesson starts. With fewer pitches than players, it shares the most frequent pitches first and tries alternating their occurrences. It tries other ways to distribute the occurrences or other shared pitches if necessary. With more pitches than players, some players get two pads side by side. The controller shuffles the players and palette colours when applying a valid assignment. The phone labels distinct pitches from lowest to highest, starting at 1. Pads that share a pitch keep the same number and their assigned colours. Standard note names determine pitch order. Custom labels follow in declaration order. The tree shows the sounding pad's colour during the demonstration, and the phone highlights that pad. Retries keep the same players and assignments. A player who sits out stays joined. Ending a lesson and starting it again makes a fresh draw.

The timing and sequence rules in section 4.5 both lead to the reveal ceremony, where the tree draws one unlearned word. Extra taps are reported in the browser console. All joined phones can open **Vocabulary** to see the learned signs and glosses. When the tree is idle, each learned entry can display its sign silently for the configured sign duration. Learned words survive phone reconnection, source changes, and controller restarts. Progress expires 60 minutes after the last accepted game interaction. Background status checks do not extend the session. Returning to Animal Talk opens the lobby with any saved words. After every word has been learned, Show and Vocabulary remain available.

Each completed failed attempt increases the lesson's current timing tolerance by 2.5%, rounded to an audio frame. Growth stops at the excerpt length, which already covers every possible offset during a response. Replaying the demonstration and retrying the lesson keep the widened tolerance. The round report logs the tolerance used to score that attempt.

After an unsuccessful attempt, each participating phone shows the collective performance as two rows, **Expected** and **Played**. The controller supplies the authored onset frames, actual tap frames, assigned players and colours, and existing match results. Both rows share a continuous axis relative to the start of the backing. **Played** keeps every accepted tap, including unmatched taps and any accepted onsets outside the score's range, in arrival order. The phone outlines the owner's notes in both rows and shows the group and personal matched counts.

The rows and beat grid scroll together. Drag or swipe anywhere on the track to move it horizontally. The scrollbar is hidden, and the track can also be scrolled with the arrow keys when focused. Rectangles are 36 CSS pixels wide when space allows and narrow to 20 pixels to fit close taps on the same lane. Extra lanes appear when the numbers need more room. Exactly simultaneous taps share a vertical mark at their true onset. Each lane is about 32 pixels high. The comparison stays visible in the discussion phase, hides during a demonstration or a new attempt, and is replaced by the latest failure. Reconnecting restores it for the same attempt.

The controller publishes changes to a joined phone's panel over an event stream. Phones keep the last panel state during transport failures and retry submitted actions with the same action ID. The controller returns the cached result for duplicate deliveries so one action is applied once. While an action is pending, the phone disables the next menu action and keeps playable pads available.

Animal Talk allows up to 160 ms of queued scheduled audio during the demonstration and the part of the count-in before input can score. The target returns to 40 ms for interactive playback. The extra queue headroom protects the metronome against delayed controller updates.

The public [vocabulary.ini](../animal_talk/vocabulary.ini) contains the sample palette, words and personal clues. The display settings below reload when Animal Talk is re-entered.

| Setting in `[display]` | Sample | Meaning |
|---|---:|---|
| `block_length` | 10 | LEDs per alternating colour block |
| `sign_ms` | 1000 | Minimum duration of each clue sign and duration of a standalone sign preview |
| `word_gap_ms` | 250 | Dark pause between words in one clue part |
| `part_gap_ms` | 750 | Dark pause between clue parts |
| `note_gap_ms` | 40 | Dark interval within the end of a musical note, capped at one quarter of its duration |

Use a UTF-8 vocabulary INI. Add a `word` line for each entry. Each line gives its identifier, a WAV path relative to the INI, two palette names, and an optional written gloss for the phones. Colour values use `0xRRGGBB`. To use private content, point the controller service's `ANIMAL_TALK_VOCABULARY` environment variable at the private INI and place its WAV files alongside it. The controller sends only learned entries to the HTTP server.

Vocabulary swatches and group markers on the phone use a minimum HSL lightness of 50% and retain the configured hue and saturation. The tree uses the RGB values from the INI.

#### Introduction and personal clues

The optional `[intro]` WAV plays once per saved session when Animal Talk starts. Join is available during the recording. The phone's **Rules** panel explains the actions and shows the grouping signs. Any joined player can replay the audio when the tree is idle.

The `[clues]` section supplies `join_prompt`, the question shown on the Join screen. Python folds case and removes whitespace and diacritics before passing the answer to the controller. Use the resulting key as the suffix of a `[clue.<key>]` section. Keys accept up to 23 lowercase ASCII letters, digits, hyphens or underscores. For example, `Sněžná sova` matches `[clue.sneznasova]`. After joining, the player’s original answer appears in smaller type beside the Animal Talk heading on their phone and survives a page refresh. Joining as a helper gives access to Lesson and Vocabulary. A matching answer also enables **Show** for that player's clue. The whole group watches the same tree.

```ini
[grammar]
open = TEAL, TEAL
close = PURPLE, PURPLE

[clues]
join_prompt = Jaké je tvoje zvíře?

[clue.sneznasova]
words = (ABOVE) (SMALL WATER)

[clue.vlk]
words = (HOME (BIG WATER))
```

Parentheses display the two reserved signs. The longer pause separates top-level groups. Use repeated `words` lines for longer expressions. The lesson pool contains the union of the content words used in the personal clues. Players see the group signs from the start.

#### Feedback, progress and calibration

The **Mystery?** menu entry opens the game's dedicated page at `/animal_talk.html`. The HTTP server asks for the password until someone unlocks it. The server ignores letter case and whitespace. The first correct answer starts the game and opens it for everyone until the HTTP server restarts. Refreshing the game page reconnects the browser. **Tree controls** opens the menu while the active source keeps running. The menu gets its entries from JavaScript source modules. A new menu source registers its entry and any controls or stylesheet in its own module, then adds a single import to `http/js/tree_controls.js` in the HTTP repository.

After a lesson attempt, the controller plays the existing `sound/level_cleared.wav` or `sound/level_failed.wav`. The bundled tick covers installs without those older WAVs.

Progress is saved in the controller checkout at `animal_talk/progress`. To place it elsewhere, set `ANIMAL_TALK_PROGRESS` on the controller service. The progress file is local to the vocabulary INI in use. The admin page's **Give a word** button reveals one random unlearned word when the tree is idle. **Super tap** marks the active attempt for success during the count-in or response. The attempt plays out, followed by the normal feedback, vocal reward, and word reveal. The score report retains the actual tap results and records the override as `super_tap`. **Reset game** clears the group's progress and restarts the lobby after confirmation.

The unlinked admin page at `/animal_talk_calibration.html` also reads the active rhythm and language palettes from the controller. Start Animal Talk on the tree and open the page directly. The palettes load when the page opens. Press a swatch to light the strip in that colour, or use the custom controls to compare two colours in alternating blocks. The previews use the configured block length, run for five seconds and can be stopped or replaced. Show and Lesson are available again once the preview ends. Calibration requests cannot replace a clue, reveal or lesson.

Preview values are temporary. To keep a colour, copy its `0xRRGGBB` value to the active vocabulary INI. Use `[colours]` for language signs and `[rhythm_colours]` for musical pads and notes. Define up to 16 distinct colours in each palette. Rhythm colour names can include spaces and Czech letters.

Lessons use the palette in `[rhythm_colours]`. If you have an older INI, remove the `[rhythm_roles]` section. The controller supports up to six joined players.

### M3a — Musical playback upgrade

The playback and reward changes in sections 6.3.1 and 6.3.2 are implemented. The Windows and Pi builds passed. Pi PCM captures verified overlapping releases, same-pitch retriggers, the feedback delay and natural final tail, sample-aligned vocal and backing playback, and word reveal after the reward.

Acceptance/verification:

- Play the same cached pitch at two or more durations and tempos. Check that the pitch stays the same and each note gets its own release.
- Play several consecutive score notes, including short notes and same-pitch retriggers, over an uninterrupted backing. The preceding releases continue naturally; the intended musical note onsets and LED boundaries are unchanged.
- Compare the result against the preferred offline overlapping-choir render. Check attacks, release character, loudness/headroom, clipping, note separation, and intelligibility against the backing with the owner and family.
- Check simultaneous/erroneous input, bounded voice-pool exhaustion, ordinary effects, source exit/re-entry and reset; no stuck voices, stale sample references, unintended replacement of the backing, or regressions in older modes.
- Verify that the final notes release, the feedback jingle follows the suspense pause, and a failed attempt can be retried. On success, check that the backing and vocal excerpts start together and finish before the word reveal.
- Verify native and Pi builds, then measure input latency, audio/light alignment, CPU/memory and playback stability with multiple active voices on the tree. Check cache refill behaviour during overlapping notes and two-stem playback.

### M4 — Content and final playtest

Prepare the selected repertoire, voice cues, final private vocabulary and cryptic clue. Test the actual hardware with a small mixed-ability group using a non-secret trial clue. Check enjoyment, learnability, how much discussion happens, session length, and whether the physical search is a satisfying conclusion. Install the private real configuration only for the final event.

## 8. Open decisions checklist

| Topic | Question / decision needed |
|---|---|
| Hardware | Pi model, OS, audio connection/backend, LED frame cadence and concurrent audio compatibility |
| Participants | Assignment stability for 3–6 players, late joining and dropouts |
| Repertoire | Final excerpts from authorized recordings and/or familiar/original tunes, tempo/offset alignment, ornament and whistle treatment, phrase length and how selection adapts to group size |
| Lead sound | Dave Choir layered ah/oh in original written register and overlapping releases agreed; refine ADSR, loudness/headroom and sample preparation after listening tests |
| Rhythm palette | Actual distinguishable colours/shades, number, brightness, how to present identity on phones |
| Language palette | Exact colours, block length, shared sign duration, phrase timing, repeated transmissions |
| Response semantics | Playtest score-based note lengths, the closest-event fallback and closely spaced taps with real music |
| Audio upgrade | Compare the production choir with the offline render and verify latency, cache behaviour, resource use and stability on the tree |
| Timing / scoring | Clock source, compensation, tolerance, quantization (if any), mismatch feedback, retry rules |
| Protocol | Browser transport and controller feedback, session identifiers, busy/ready semantics and state recovery |
| Persistence | What survives mode changes, controller/server restart, game reset and rejoining |
| Content deployment | Final clue and vocabulary, plus direct deployment of the private choir samples and recording stems on the Pi |
| Development | Existing build/test workflow and any local divergences, precise source/API changes after inspection |

### Tree controls TODO

These follow-ups can wait until Animal Talk is finished.

- [ ] Investigate why **Load colours** gives no visible result and make the result or error clear in the menu.
- [ ] Tell players when a mode requires a connected gamepad. Add controller reporting where needed to distinguish a missing gamepad from a game waiting to start.
- [ ] Open the LED Painter editor directly from its mode button, either in the same page like Animal Talk or in a dedicated editor window.

## 9. Development and specification workflow

The authoritative copy of this Markdown file will live in `LED_controller/docs/Christmas2026.md` once placed there by the owner or development agent. The second repository can refer to it rather than keeping an independent duplicate. Use a development branch in each repository (e.g. `christmas-2026`, exact name to be agreed); eventually merge the tested implementation into the normal main branch. Preserve existing Git histories, inspect working-tree status before edits, keep changes focused, and review coordinated changes across repositories before committing. Do not push or merge without the owner's direction.

The Design ChatGPT project holds the discussion and snapshots. The local development project/Codex and Visual Studio work on the repositories. **The owner prefers to upload the current Markdown specification into the design conversation from time to time rather than use GitHub as a synchronization mechanism.** An uploaded file is a snapshot, not a live link. Do not assume changes in the development checkout are visible to the design conversation or vice versa.

When revising this document, increment the version/date, record substantive changes below, and distinguish implemented behavior from design decisions and remaining proposals. Implementation findings that alter the experience (e.g. timing, palette, player roles) should be brought back to the design discussion rather than quietly changing the rules. On receiving an uploaded newer copy, use it as the current baseline and compare it with prior decisions when relevant. Transfer agreed changes back to the authoritative local file; do not create competing authoritative versions.

### Revision history

| Version | Date | Change |
|---|---|---|
| 0.1 | 2026-12-05 | Initial design baseline consolidated from the design conversation; no implementation or hardware verification yet. |
| 0.2 | 2026-12-05 | Recorded M0 repository, transport, audio and tree hardware findings and the proposed two-phone prototype. |
| 0.3 | 2026-12-05 | Clarified the monophonic lead and revised M1 to test a shared lead voice with uninterrupted backing. |
| 0.4 | 2026-12-05 | Recorded the M1 source, phone controls, beat-end rule and isolated playback verification. |
| 0.5 | 2026-12-05 | Updated the prototype audio path to match the Animal Talk source name. |
| 0.6 | 2026-12-05 | Aligned the Python module, phone page, controller command and audio setting with the Animal Talk name. |
| 0.7 | 2026-12-05 | Recorded the M2 tryout, demonstration, response, and debug scoring flow. |
| 0.8 | 2026-12-05 | Moved Animal Talk tap diagnostics and round reports to the browser console. |
| 0.9 | 2026-12-05 | Gave the demonstration the same count-in as the response and made practice available between rounds. |
| 0.10 | 2026-12-05 | Moved the musical rounds and tolerance to INI and added a second excerpt from the same backing WAV. |
| 0.11 | 2026-12-05 | Added pitch and response-relative timing to extra-tap debug reports. |
| 0.12 | 2026-12-05 | Recorded the 3–6 player range, random vocabulary draws, and equal-duration signs made from unordered colour pairs. |
| 0.13 | 2026-12-05 | Added the sample Show, Teach and Vocabulary flow, configurable sign timing and charts for groups of three to six. |
| 0.14 | 2026-12-05 | Added on-tree calibration for both palettes and moved the rhythm RGB values into the optional vocabulary INI section. |
| 0.15 | 2026-12-05 | Removed the calibration key and service setup. The unlinked page loads directly. |
| 0.16 | 2026-12-05 | Moved the Animal Talk game logic and INI files into the top-level `animal_talk` folder. |
| 0.17 | 2026-12-05 | Limited pads to Teach, added standalone display of learned signs, and rotated lesson charts by group size. |
| 0.18 | 2026-12-06 | Added Teach feedback and reveal cues, hour-long progress, admin controls, and a regular Animal Talk source button. |
| 0.19 | 2026-12-06 | Made the Animal Talk screen replace the tree menu until players return to Tree controls. |
| 0.20 | 2026-12-06 | Built the refreshed tree menu from JavaScript source modules, with Animal Talk supplying its own screen and styling. |
| 0.21 | 2026-12-06 | Recorded the deferred colour loading, gamepad feedback and Painter launch work. |
| 0.22 | 2026-12-06 | Added the spoken introduction, family-question joins, personal clues, and nested grouping signs. |
| 0.23 | 2026-12-06 | Made rhythm palette names, colours and per-role assignments explicit in the vocabulary INI. |
| 0.24 | 2026-12-06 | Moved pitch WAV mappings into the round configuration and assigned notes and one or two pads per player when Teach starts. |
| 0.25 | 2026-12-07 | Assigned colours per pad at the start of Teach, with pitch-change constraints, shared pitches, and separate colours for split pads. |
| 0.26 | 2026-12-07 | Counted vocabulary entries from their word lines, resolved relative WAV paths from each INI, and moved lesson planning into its own C module. |
| 0.27 | 2026-12-07 | Recorded the selected Dave Choir timbre/register, preferred overlapping release tails, runtime note envelopes and polyphonic PCM sampler upgrade, asset alignment/licensing constraints, and pending M3a acceptance tests. Preserved the existing implementation record. |
| 0.28 | 2026-12-07 | Added a suspense pause before feedback and aligned backing and vocal stems for the success reward. Kept the existing cache and ordinary effect behaviour as the starting point and recorded private audio deployment. |
| 0.29 | 2026-12-07 | Implemented overlapping note releases, delayed feedback and the two-stem reward before the word reveal. Verified the sequence on the Pi using synthetic fixtures. |
| 0.30 | 2026-12-08 | Added the required per-round `beats_per_bar` setting for the demonstration and response count-ins. |
| 0.31 | 2026-12-08 | Made lesson controls available to any joined player while the lesson is waiting, including starting an attempt before watching the demonstration. |
| 0.32 | 2026-12-08 | Brightened the Vocabulary swatches on the phone using the existing language palette. |
| 0.33 | 2026-12-08 | Used the matched score event's written duration for response taps and allowed late notes and their releases to finish past the backing excerpt. |
| 0.34 | 2026-12-08 | Added configurable dark note separators and tap audio diagnostics. Aligned the description of Teach draws with the personal clue pool. |
| 0.35 | 2026-12-08 | Increased the timing tolerance by 2.5% after each failed attempt and restored the configured tolerance at the start of each new lesson. |
| 0.36 | 2026-12-11 | Pushed game updates to phones, retried actions safely, accepted early matching taps, and increased the queue headroom for scheduled metronome playback. |
| 0.37 | 2026-12-12 | Added numbered pads and shared performance timelines with personal highlighting after failed attempts. |
| 0.38 | 2026-12-12 | Added round difficulty, shared completion tracking and a Different lesson action. |
| 0.39 | 2026-12-12 | Added optional per-round backing and vocal levels for the reward mix. |
| 0.40 | 2026-12-12 | Added the configurable word ceremony and renamed the player-facing Teach control to Lesson. |
| 0.41 | 2026-12-12 | Added optional Entish pronunciation for clues and the word revelation ceremony. |
| 0.42 | 2026-12-12 | Displayed the joined animal answer and let timeline rectangles narrow before stacking. |
| 0.43 | 2026-12-13 | Added optional subdivisions and accented main beats to both lesson count-ins. |
| 0.44 | 2026-12-13 | Added sequence-based success at 75% timing and kept timing-based success with extra taps. |
| 0.45 | 2026-12-13 | Added independent reward excerpt boundaries and recorded the private repertoire settings. |
| 0.46 | 2026-12-13 | Made vocabulary entries tappable, showed both swatches for every word, and added words after the spoken gloss finishes. |
