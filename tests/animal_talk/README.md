# Animal Talk integration tests

The browser runner opens **Mystery?** and unlocks the game before joining players. Use `--only unlock` with a fresh fixture server to test the password prompt, cached menu route and shared unlock on their own.

The suite drives the standalone Animal Talk phone page with up to six separate Chromium browser contexts. Each context gets its own session. The page uses the regular HTTP handler, Animal Talk adapter, and ZeroMQ protocol. A small Linux test executable runs the real C source, lesson planner, and mixer with the existing fake LED buffer. It generates its own score and WAV files. The full tree menu and GPIO driver are outside the test.

See the [initial baseline](BASELINE.md) for the reproduced failures and hardware measurements.

## Run locally

Use Linux or WSL for the controller and server. Install a C compiler, ZeroMQ development headers (`libzmq3-dev`), Python 3 with pyzmq (`python3-zmq`), and Node.js 20 or later for the browser runner. The ALSA build also needs `libasound2-dev`.

From `tests/animal_talk` in the controller checkout, install the browser dependencies once.

```sh
npm install
npx playwright install chromium
```

In one terminal, start an isolated test stack. Use a fresh output directory for each run.

```sh
python3 server.py --web /path/to/LED_programs --output results/baseline --tempo 120
```

After the server prints `READY`, run the browser checks in a second terminal. The test exits with status 1 when an assertion fails and still writes the case results. To run only a subset, pass `--only play`, `--only feedback`, `--only network`, `--only admin`, `--only endurance`, or `--only traffic` with `--traffic`.

```sh
node browser.mjs --output results/baseline/browser-results.json
```

For a faster endurance run, start a separate simulated instance with `--tempo 600 --speed 3` and run `--only endurance`. It defaults to 100 demonstration/attempt pairs. Each attempt intentionally misses every note to keep the same lesson in play. The runner checks the player slots, note assignments, attempt IDs, scores, and pending notes after every pair. If it has to reload a stranded phone, it records the cycle, continues, and flags the run as failed.

Stop the server with Ctrl+C or SIGTERM to flush both captures, then run the PCM and timing checks.

```sh
python3 analyze.py results/baseline
```

The server binds to loopback and has its own ZeroMQ command and update endpoints. Its snapshot route and controller command exist only in the isolated test runner and test build. To run Chromium on a different machine, forward the port over SSH (for example `ssh -N -L 8765:127.0.0.1:8765 pi@HOST`) and pass `--url http://127.0.0.1:8765`. For an existing supported Chromium installation, set `PLAYWRIGHT_CHROMIUM_EXECUTABLE`. Set `PLAYWRIGHT_MODULE` to an existing Playwright installation if needed.

## Lesson selection

Start the server with the multi-round selection fixture, then run the selection cases in a second terminal.

```sh
python3 server.py --web /path/to/LED_programs --output results/selection --fixture selection --tempo 120
node browser.mjs --only selection --output results/selection/browser-results.json
```

The fixture covers difficulty defaults and tie-breaking, skipping incompatible rounds, progression after success, and replay after all compatible rounds have been completed. The browser cases check that retries keep the same players, pads and adaptive tolerance, and that changing lessons resets the tolerance without revealing a word. They check that five joined players can take two four-note lessons and that all five receive pads again in a full-group lesson. The play fixture checks the button when no alternative fits.

## Success criteria

The scoring fixture uses eight notes so six timing matches land exactly on the 75% boundary. Its browser cases check success with extra taps when every note matches, sequence success at the boundary, failure below the boundary, and failure with a wrong colour order, additional tap, or omission. They also check the reward, reveal, timing tolerance growth after failure, and Super tap.

```sh
python3 server.py --web /path/to/LED_programs --output results/scoring --fixture scoring --tempo 120
node browser.mjs --only scoring --output results/scoring/browser-results.json
```

## Reward excerpts

The reward fixture runs four lessons with both boundaries set, each boundary set alone, and both omitted. The browser checks that the original notes still score and that the vocabulary updates only after the reward. The PCM analyzer checks the original lesson excerpt, both aligned reward stems with independent gains, and the silence before the reveal announcement.

```sh
python3 server.py --web /path/to/LED_programs --output results/reward --fixture reward --tempo 120
node browser.mjs --only reward --output results/reward/browser-results.json
```

Stop the server to flush its captures, then run `python3 analyze.py results/reward --require-stable-count-in`.

## Entish speech

Use the Entish fixture for a clue shown before and after a word is learned. It generates short reference WAVs for a reversed syllable pair and a repeated pair. It also includes silent grouping signs. The browser checks that both vocabulary entries show two swatches and can preview their signs by click or keyboard.

```sh
python3 server.py --web /path/to/LED_programs --output results/entish --fixture entish --tempo 120
node browser.mjs --only entish --output results/entish/browser-results.json
```

Stop the server to flush its captures, then run `python3 analyze.py results/entish`. The analyzer compares rendered samples with the fixture WAVs, checks the LED transitions and gaps, verifies that a reveal speaks Entish followed by Czech, and flags playback queue gaps during speech. It also checks that both a lesson reward and an admin grant add the word only after the gloss finishes.

## Faults and audio diagnostics

The play group checks perfect performances with two through six clients and checks that every joined player has an assigned, visible pad. The boundary cases isolate the first note and verify the actual arrival phase and frame are within tolerance. The group also submits an extra tap alongside a scored tap and another 8 ms later. A custom performance uses zero-based score-event and browser indices, one default timing error in milliseconds, and optional per-event overrides. Extra taps with the same `atMs` are dispatched together through their pads.

```sh
node browser.mjs --only play \
  --plan '{"skip":[2],"timingError":12,"offsets":{"0":5},"extra":[{"player":0,"pad":0,"atMs":120}]}'
node browser.mjs --only network --offline-ms 700
node browser.mjs --only feedback
node browser.mjs --only traffic --traffic 30
```

The network group drops a successful tap reply and verifies that the retry uses the same action ID and scores the tap only once. It also checks that a submitted action retries across a brief offline period, that the next action waits for a pending reply, and that idle browsers send no status requests. The traffic group generates artificial load with six concurrent status requests per browser per burst, for 1,080 requests with six browsers and 30 bursts. The controller can inject stalls with `--stall-every 35 --stall-ms 90`. Set `--update-ms 20` to approximate the production controller's 20 ms frame interval. The test defaults to 5 ms to keep scheduling error small during browser input tests.

The feedback group checks that a player sees their original animal answer after joining and refreshing. It tests numbered pads with six players, compares a failed performance across three phones, and verifies the scroll and report lifecycle. A generated report checks rectangle widths and stacking for close, simultaneous and post-excerpt onsets independently of browser delivery jitter.

The admin cases use a generated announcement WAV and a shortened word ceremony. They check that the new word appears in the shared vocabulary during the ceremony. The controller trace records the announcement, gloss, wave and fade boundaries as audio frames and samples LED colours during the animation.

| File | What it records |
|---|---|
| `browser-results.json` | Case results, requested performances, controller arrival of the first tap, tap replies and browser errors |
| `trace.jsonl` | Monotonic nanosecond timestamps, scheduled count-in frames, accepted PCM submissions, estimated audible frames, controller phase changes, incoming commands, LED colour pairs, starvation and ALSA recovery attempts |
| `submitted.pcm` | Stereo signed 16-bit PCM at 44.1 kHz, captured from successful submissions. The test metronome is isolated on the left channel for exact onset detection. |
| `settings.json`, `controller.log` | Backend, tempo and timing settings, and controller messages |

The analyzer checks tick count, spacing, accent levels and the backing onset directly in PCM. It reports the range of wall-clock spacing at the controller's first observation of each audible tick frame. Trace events and PCM share the same frame numbering. The estimated range has the resolution of the controller's update loop. Large update gaps can delay those observations. `pcm_issues` controls the analyzer's exit code. Use `--require-stable-ticks` to also fail if the queue ran dry between the start of a count-in and the end of its final tick. Use `--require-stable-count-in` to include the rest before the backing starts.

To exercise both demonstration and response with subdivisions, start a fresh test server and run one endurance cycle. At 133 BPM a beat spans 19,895 frames, so the test catches drift from repeatedly rounding a subdivision interval. Repeat with `--ticks-per-beat 2`, `3`, or `4`, and omit the flag for the legacy default. `--beats-per-bar` defaults to 3 and can be set to 16 to exercise the largest count-in.

```sh
python3 server.py --web /path/to/LED_programs --output results/subdivided --tempo 133 --ticks-per-beat 4
node browser.mjs --only endurance --repeats 1 --output results/subdivided/browser-results.json
```

Stop the server to flush the capture, then run `python3 analyze.py results/subdivided --require-stable-count-in`.

The long-release fixture checks that a count-in started immediately after a demonstration waits for the last note to decay. Start the server with `--fixture count-in-tail --tempo 120`, run the browser with `--only count-in-tail`, then run the PCM analyzer on that capture.

To listen to the submitted mix, import the raw file as stereo 44.1 kHz signed 16-bit PCM in an audio editor. On the Pi or another little-endian host you can also convert it with `ffmpeg -f s16le -ar 44100 -ac 2 -i submitted.pcm submitted.wav`.

### ALSA on the Raspberry Pi

Use `--audio alsa --pcm null` for the ALSA call path without a hardware playback clock. Real hardware runs must use an explicit PCM name and real-time speed. With the device idle, for example on a Pi with a HiFiBerry DAC+ ADC:

```sh
python3 server.py --web /path/to/LED_programs --output results/hifiberry \
  --audio alsa --pcm hw:CARD=sndrpihifiberry,DEV=0 --tempo 120 --update-ms 20
```

The capture proves which frames were handed to ALSA. ALSA delay and recovery events indicate what happened to the device queue. For acoustic verification or proof of the exact output after an underrun, record the physical output separately.
