# Animal Talk baseline, 11 December 2026

The fixture ran on the Raspberry Pi with fake LEDs. Playwright drove Chromium on Windows through an SSH tunnel to the isolated HTTP server. The game used generated WAVs and one round that admits two through six players. The installation's private rounds and live service were outside the run.

## Browser and scoring

| Case | Observation |
|---|---|
| Perfect performance | All group sizes from two through six completed a 6/6 performance. In one rerun the four-player case stopped on an `unavailable` response during setup. |
| Pad assignment | Every participating client in the completed performances had at least one assigned note and a visible pad for each assignment. |
| First note before backing | The controller received the tap at **−44.49 ms** in `count_in`, inside the fixture's ±100 ms scoring window. The tap was ignored and the first note was unscored. `play_tap()` enables scoring only in `response`. |
| First note after backing | The controller received the tap at **+8.28 ms** in `response`. The first note matched. |
| Simultaneous and closely spaced taps | The calibrated run scored all six written notes and recorded both extras, 11 ms apart at the controller. |
| Lost status response and 700 ms offline | Both stranded a joined browser with its pads hidden after connectivity returned. The server still had its session. `showState()` clears the browser state on failure and `refresh()` stops polling when that state is empty. |

Use `--tempo 120` on the test server and run `browser.mjs --only play` or `--only network` to reproduce. The run with injected timing error and a missed note recorded five matches and one miss.

## Endurance

The accelerated six-player run completed **100 demonstrations and 100 responses** with no browser reload, changed player slot or pad assignment, stale score, or pending note after feedback. The analyzer found all 600 ticks at their expected PCM frames, with 4,410 frames between ticks and no stray tick onsets. An earlier run stalled before cycle 99 with the demonstration button hidden while the player was still joined.

## Audio

At 120 BPM the PCM marker spacing was 22,050 frames, or 500 ms. All captured count-ins in the following runs had their three ticks at the scheduled PCM frames. The last column gives the interval between controller observations of successive audible tick frames.

| Backend and load | Count-ins | ALSA underruns | Observed spacing |
|---|---:|---:|---:|
| Simulated, 1,080 additional status requests | 1 | — | 496.64–502.90 ms |
| HiFiBerry, no deliberate stall | 6 | 1 | 497.53–583.03 ms |
| HiFiBerry, 90 ms stall every 35 updates at a 20 ms update interval | 6 | 54 | 491.68–597.93 ms |

Twelve hardware underruns in the deliberate stall run occurred while submissions were in a count-in. The largest update gap during playback was 125.24 ms. ALSA recovery and wall-clock timing show a playback interruption even when the submitted audio file has all the samples. The test did not record the analog output, so the exact audible tick count during an underrun is unknown.

The simulated traffic run completed all 1,080 additional requests and had a 7.97 ms maximum playback update gap. It did not reproduce a missing tick from status traffic alone. The three-beat ALSA null test also rendered all four count-ins with no ALSA underruns. The null device does not provide a hardware playback clock.

## Verification after the fixes

- The first note matched at −28.00 ms during count-in and at +59.52 ms during the response. A tap at −191.66 ms, outside the tolerance, was ignored and did not add an extra.
- Dropping the accepted reply for a scored tap produced a retry with the same action ID. The response still finished with six matches and zero extra taps. A demonstration request retried successfully after a 700 ms interruption, and the joined browsers received the new phase through the event stream. The next action stayed disabled while the previous reply was pending. Idle browsers sent zero status requests.
- The normal HiFiBerry run recorded six complete count-ins and zero underruns during a count-in. The 90 ms stall run recorded twelve complete count-ins. No underrun occurred between the start of a count-in and the end of its final tick. Two occurred in the rest after the final tick, before the backing started. Long stalls still affect sections that use the shorter interactive audio buffer.
- The final browser regression run also reported two simulated starvation events during the ticks under concurrent host load. The largest playback update gap in that run was 347 ms. All scheduled tick samples were present in its PCM.
- The final accelerated endurance run completed 100 demonstrations and 100 responses without a reload or stale state. It captured all 600 ticks at their scheduled frames. Its longest update gap was 596 ms and the simulator reported six starvation events during the tick windows.
