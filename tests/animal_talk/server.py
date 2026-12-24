#!/usr/bin/env python3
"""Start an isolated real HTTP/ZeroMQ/controller stack with deterministic WAV fixtures."""

import argparse
import array
import contextlib
import json
import math
import os
from pathlib import Path
import signal
import socket
import subprocess
import sys
import time
import wave


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
RATE = 44100
TICK_AMPLITUDE = 12000
BACKING_MARKER = 500
ROUND_HEADER = """[animal_talk]
round = {preferred}

[instrument]
attack_ms = 8
decay_ms = 0
sustain_percent = 100
release_ms = 40
gain_percent = 75

[notes]
G5 = g.wav
C5 = c.wav
E5 = e.wav
"""

ROUND = """
[round.{number}]
backing = backing.wav
vocal = vocal.wav
start_ms = {start_ms}
end_ms = {end_ms}
bpm = {tempo}
beats_per_bar = {beats_per_bar}
tolerance_ms = {tolerance}
"""

PERFORMANCE_PITCHES = ("C5", "E5", "G5", "C5", "E5", "G5")
SCORING_PITCHES = ("C5", "E5", "C5", "C5", "E5", "C5", "E5", "C5")
SELECTION_ROUNDS = (
    (90, 5, 85, ("C5", "E5", "C5", "E5")),
    (6, 1, 100, ("C5", "D5", "E5", "F5", "G5")),
    (20, 1, 100, PERFORMANCE_PITCHES),
    (10, None, 70, ("C5", "E5", "E5", "C5")),
    (30, 2, 85, ("E5", "G5", "E5", "G5")),
)
REWARD_FIELDS = {
    1: "reward_start_ms = 100\nreward_end_ms = 1660\n"
       "reward_backing_gain_percent = 60\nreward_vocal_gain_percent = 125\n",
    2: "reward_start_ms = 100\n",
    3: "reward_end_ms = 1660\n",
    4: "",
}

VOCABULARY = """[display]
block_length = 4
sign_ms = 50
word_gap_ms = 10
part_gap_ms = 20
note_gap_ms = 20

[reveal]
wav = announcement.wav
announcement_wait_ms = 400
sign_wait_ms = 200
wave_ms = 600
fade_ms = 250

[rhythm_colours]
BLUE = 0x2674ff
RED = 0xc04020
GOLD = 0xffba24

[colours]
RED = 0x420000
TEAL = 0x002040

[vocabulary]
word = HOME, gloss.wav, RED, TEAL, Home

[clues]
join_prompt = Your test word?

[clue.test]
words = HOME
"""

ENTISH = """[entish]
directory = entish
RED = 5
TEAL = 2

"""


def write_wave(path, ms, left=0, right=0, frequency=0):
    samples = array.array("h")
    for frame in range(ms * RATE // 1000):
        pitch = int(right * math.sin(2 * math.pi * frequency * frame / RATE)) if frequency else right
        samples.extend((left, pitch))
    if sys.byteorder != "little":
        samples.byteswap()
    with wave.open(str(path), "wb") as file:
        file.setparams((2, 2, RATE, 0, "NONE", "not compressed"))
        file.writeframes(samples.tobytes())


def create_fixtures(work, tempo, fixture, beats_per_bar=3, ticks_per_beat=None):
    folder = work / "sound" / "animal_talk"
    folder.mkdir(parents=True)
    rounds = ROUND_HEADER.format(preferred=90 if fixture == "selection" else 1)
    entries = ((1, None, 100, PERFORMANCE_PITCHES),)
    start_ms = 0
    excerpt_ms = 760
    step_ms = 120
    first_note_ms = 0
    vocabulary = VOCABULARY
    pitches = [("c", 523), ("e", 659), ("g", 784)]
    if fixture in ("selection", "reward"):
        vocabulary = vocabulary.replace("[vocabulary]", "BLUE = 0x000042\nGREEN = 0x004200\n\n[vocabulary]")
        vocabulary = vocabulary.replace("[clues]", """word = SKY, gloss.wav, BLUE, BLUE, Sky
word = LEAF, gloss.wav, GREEN, GREEN, Leaf
word = SEA, gloss.wav, BLUE, GREEN, Sea
word = ROCK, gloss.wav, RED, BLUE, Rock

[clues]""").replace("words = HOME", "words = HOME SKY LEAF SEA ROCK")
    if fixture == "selection":
        rounds += "D5 = d.wav\nF5 = f.wav\n"
        entries = SELECTION_ROUNDS
        pitches.extend([("d", 587), ("f", 698)])
    elif fixture == "entish":
        vocabulary = ENTISH + vocabulary.replace("[vocabulary]", "BLUE = 0x000042\n\n[vocabulary]")
        vocabulary = vocabulary.replace("[clues]", """word = WATER, gloss.wav, TEAL, TEAL, Water

[grammar]
open = RED, RED
close = BLUE, BLUE

[clues]""").replace("words = HOME", "words = (HOME WATER) (WATER)")
        entish = work / "entish"
        entish.mkdir()
        # HOME lists syllable 5 first. Provide only the canonical 2_5 file.
        write_wave(entish / "whale_2_5.wav", 160, right=3150, frequency=570)
        write_wave(entish / "whale_2_2.wav", 25, right=2900, frequency=710)
    elif fixture == "scoring":
        entries = ((1, None, 100, SCORING_PITCHES),)
        excerpt_ms = 2200
        step_ms = 250
        first_note_ms = 180
    elif fixture == "reward":
        entries = tuple((number, None, 100, PERFORMANCE_PITCHES) for number in REWARD_FIELDS)
        start_ms = 300
        first_note_ms = 60
    elif fixture == "count-in-tail":
        rounds = rounds.replace("release_ms = 40", "release_ms = 700")
        excerpt_ms = 660
    for number, difficulty, tolerance, notes in entries:
        rounds += ROUND.format(number=number, tempo=tempo, tolerance=tolerance,
                               beats_per_bar=beats_per_bar, start_ms=start_ms, end_ms=start_ms + excerpt_ms)
        if ticks_per_beat is not None:
            rounds += f"ticks_per_beat = {ticks_per_beat}\n"
        if difficulty is not None:
            rounds += f"difficulty = {difficulty}\n"
        if fixture == "reward":
            rounds += REWARD_FIELDS[number]
        rounds += "".join(f"note = {pitch}, {first_note_ms + i * step_ms}, 60\n" for i, pitch in enumerate(notes))
    (work / "rounds.ini").write_text(rounds, encoding="utf-8")
    (work / "vocabulary.ini").write_text(vocabulary, encoding="utf-8")
    # Distinct left-channel levels mark ticks and the first frame of the backing.
    write_wave(folder / "tick.wav", 35, left=TICK_AMPLITUDE)
    for name, frequency in pitches:
        write_wave(work / (name + ".wav"), 1800 if fixture == "count-in-tail" else 1100,
                   right=3500, frequency=frequency)
    recording_ms = 1800 if fixture == "reward" else excerpt_ms
    write_wave(work / "backing.wav", recording_ms, left=BACKING_MARKER, right=750, frequency=131)
    write_wave(work / "vocal.wav", recording_ms, right=1000, frequency=262)
    write_wave(work / "announcement.wav", 70, right=1800, frequency=350)
    write_wave(work / "gloss.wav", 50, right=2500, frequency=410)
    for name, frequency in (("level_cleared", 600), ("level_failed", 200)):
        write_wave(work / "sound" / (name + ".wav"), 20, right=2000, frequency=frequency)


def build(executable, simulated):
    sources = [
        HERE / "controller.c",
        "common/animal_talk_source.c", "common/common_source.c", "common/colours.c", "common/ini.c",
        "animal_talk/animal_talk_vocabulary.c", "animal_talk/animal_talk_rounds.c",
        "animal_talk/animal_talk_lesson.c", "animal_talk/animal_talk_progress.c", "rad_game/sound_player.c",
    ]
    command = [
        os.environ.get("CC", "cc"), "-O2", "-Wall", "-Wextra", "-Werror", "-fcommon",
        "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections", "-DANIMAL_TALK_TEST",
        "-I" + str(HERE), "-Iinclude", "-o", str(executable), *map(str, sources), "-lzmq", "-lm",
    ]
    command.extend(["-DANIMAL_TALK_TEST_SIMULATED"] if simulated else ["-lasound"])
    subprocess.run(command, cwd=ROOT, check=True)


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--web", type=Path, required=True, help="LED_programs checkout")
    parser.add_argument("--output", type=Path, required=True, help="new directory for this run")
    parser.add_argument("--port", type=int, default=8765, help="loopback HTTP port")
    parser.add_argument("--audio", choices=("simulated", "alsa"), default="simulated")
    parser.add_argument("--pcm", help="explicit ALSA PCM name, for example null")
    parser.add_argument("--update-ms", type=int, default=5)
    parser.add_argument("--speed", type=int, default=1)
    parser.add_argument("--tempo", type=int, default=600, help="fixture count-in BPM (60–600)")
    parser.add_argument("--beats-per-bar", type=int, choices=range(1, 17), default=3)
    parser.add_argument("--ticks-per-beat", type=int, choices=range(1, 5), help="omit for the controller default")
    parser.add_argument("--fixture", choices=("performance", "selection", "entish", "scoring", "reward", "count-in-tail"),
                        default="performance")
    parser.add_argument("--stall-every", type=int, default=0, help="delay every N controller updates")
    parser.add_argument("--stall-ms", type=int, default=0)
    args = parser.parse_args()
    if args.update_ms < 1 or args.speed < 1 or min(args.stall_every, args.stall_ms) < 0:
        parser.error("invalid update, speed, or stall setting")
    if not 60 <= args.tempo <= 600:
        parser.error("fixture tempo must be 60–600 BPM")
    if args.audio == "alsa" and (not args.pcm or args.speed != 1):
        parser.error("ALSA requires an explicit --pcm and real-time speed")

    web = args.web.resolve()
    output = args.output.resolve()
    output.mkdir(parents=True)
    fixtures = output / "fixtures"
    create_fixtures(fixtures, args.tempo, args.fixture, args.beats_per_bar, args.ticks_per_beat)
    executable = output / "controller"
    build(executable, args.audio == "simulated")
    sys.path.insert(0, str(web))
    os.chdir(web)
    import animal_talk
    from http_server import LEDHttpHandler, LEDHttpServerClass

    endpoint = "tcp://127.0.0.1:" + str(free_port())
    animal_talk.CONTROLLER = endpoint
    updates = "ipc://" + str(fixtures / "updates")
    animal_talk.UPDATES = updates
    env = dict(os.environ, ANIMAL_TALK_TEST_ENDPOINT=endpoint, ANIMAL_TALK_PCM=args.pcm or "null",
               ANIMAL_TALK_TEST_UPDATES=updates,
               ANIMAL_TALK_ROUNDS=str(fixtures / "rounds.ini"),
               ANIMAL_TALK_VOCABULARY=str(fixtures / "vocabulary.ini"),
               ANIMAL_TALK_PROGRESS=str(fixtures / "progress"))

    class TestHandler(LEDHttpHandler):
        @staticmethod
        def get_sys_info():
            return ""

        def do_GET(self):
            if self.path == "/__animal_talk_test__/snapshot":
                animal_talk._reply_result(self, animal_talk._controller_request("test_snapshot"))
            elif self.path == "/__animal_talk_test__/settings":
                animal_talk._reply_result(self, {"result": "ok", "rate": RATE, "speed": args.speed, "fixture": args.fixture,
                                                 "source": self.server.state["source"]})
            else:
                super().do_GET()

        def log_request(self, code="-", size="-"):
            if not self.path.startswith("/__animal_talk_test__/"):
                super().log_request(code, size)

    def stop(_signal, _frame):
        raise KeyboardInterrupt

    signal.signal(signal.SIGTERM, stop)
    with contextlib.ExitStack() as stack:
        log = stack.enter_context((output / "controller.log").open("w"))
        server = stack.enter_context(LEDHttpServerClass(("127.0.0.1", args.port), TestHandler))
        server.publish = lambda _: None  # The fixture’s controller already runs Animal Talk.
        controller = subprocess.Popen(
            [str(executable), str(output / "trace.jsonl"), str(output / "submitted.pcm"),
             str(args.update_ms), str(args.speed), str(args.stall_every), str(args.stall_ms)],
            cwd=fixtures, env=env, stdout=log, stderr=subprocess.STDOUT,
        )
        try:
            for _ in range(25):
                if controller.poll() is not None:
                    raise RuntimeError(f"controller exited with status {controller.returncode}, see {output / 'controller.log'}")
                if animal_talk._controller_request("join_info").get("result") == "ok":
                    break
                time.sleep(0.1)
            else:
                raise RuntimeError(f"controller unavailable, see {output / 'controller.log'}")
            (output / "settings.json").write_text(json.dumps({
                "audio": args.audio, "pcm": args.pcm, "rate": RATE, "speed": args.speed,
                "update_ms": args.update_ms, "tempo": args.tempo, "fixture": args.fixture,
                "beats_per_bar": args.beats_per_bar, "ticks_per_beat": args.ticks_per_beat,
                "tick_amplitude": TICK_AMPLITUDE, "backing_marker": BACKING_MARKER,
                "stall_every": args.stall_every, "stall_ms": args.stall_ms,
            }), encoding="utf-8")
            print(f"READY http://127.0.0.1:{args.port}", flush=True)
            server.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            if controller.poll() is None:
                controller.terminate()
                controller.wait(timeout=10)


if __name__ == "__main__":
    main()
