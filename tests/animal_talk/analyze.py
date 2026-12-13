#!/usr/bin/env python3
"""Verify metronome markers in the captured PCM and summarize controller timing."""

import argparse
import array
from bisect import bisect_left
from collections import Counter
import json
from pathlib import Path
import sys
import wave


def load_run(folder):
    settings = json.loads((folder / "settings.json").read_text())
    with (folder / "trace.jsonl").open() as file:
        trace = [json.loads(line) for line in file]
    samples = array.array("h")
    samples.frombytes((folder / "submitted.pcm").read_bytes())
    return settings, trace, samples


def summarize(settings, trace, samples):
    count_ins = []
    playback = {}
    gaps = []
    clocks = []
    status_commands = 0
    boundary_taps = []
    phase = None
    previous_clock = None
    expected_submit = 0
    issues = []
    rate = settings["rate"]
    for event in trace:
        kind = event["type"]
        if kind == "count_in":
            playback = {**event}
            count_ins.append(playback)
        elif kind == "phase":
            phase = event["phase"]
            if phase in ("demo", "count_in") and playback:
                playback["phase"] = phase
        elif kind == "submit":
            if event["first"] != expected_submit:
                issues.append({"noncontiguous_submit": event, "expected_frame": expected_submit})
            expected_submit = event["first"] + event["frames"]
        elif kind == "clock":
            if previous_clock:
                ms = (event["ns"] - previous_clock["ns"]) / 1e6
                gaps.append((ms, phase))
            previous_clock = event
            clocks.append(event)
        elif kind == "command":
            if event["action"] == "status":
                status_commands += 1
            if event["action"].startswith("tap") and playback and phase in ("count_in", "response"):
                offset_ms = (event["audible"] - playback["backing_start"]) * 1000 / rate
                if abs(offset_ms) <= 50:
                    boundary_taps.append({"phase": event["phase"], "slot": event["slot"],
                                          "offset_ms": round(offset_ms, 2), "ns": event["ns"]})
    if expected_submit * 2 != len(samples):
        issues.append({"submitted_frames": expected_submit, "captured_samples": len(samples)})
    left = samples[::2]
    tick_onsets = []
    on = False
    for frame, sample in enumerate(left):
        high = sample > 1000
        if high and not on:
            tick_onsets.append(frame)
        on = high

    scheduled_onsets = set()
    clock_frames = [event["audible"] for event in clocks]
    tick_gaps_ms = []
    tick_spacings = set()
    tick_peaks = set()
    tempo = settings["tempo"]
    beat_frames = (60 * rate + tempo // 2) // tempo
    beats_per_bar = settings.get("beats_per_bar", 3)
    ticks_per_beat = settings.get("ticks_per_beat") or 1
    tick_count = beats_per_bar * ticks_per_beat
    tick_amplitude = settings.get("tick_amplitude", 12000)
    backing_marker = settings.get("backing_marker")
    for count_in in count_ins:
        start, end = count_in["start"], count_in["backing_start"]
        expected_end = start + beats_per_bar * beat_frames
        expected = [start + (2 * n * beat_frames + ticks_per_beat) // (2 * ticks_per_beat)
                    for n in range(tick_count)]
        count_in["last_tick_end"] = expected[-1] + count_in["tick_frames"]
        if (count_in["beat_frames"] != beat_frames or count_in["ticks"] != tick_count or
                count_in.get("ticks_per_beat", 1) != ticks_per_beat or end != expected_end):
            issues.append({"count_in_configuration": count_in, "expected_end": expected_end,
                           "expected_tick_count": tick_count, "expected_beat_frames": beat_frames})
        if end > len(left):
            issues.append({"incomplete_count_in": count_in})
            continue
        if backing_marker is not None and (expected_end >= len(left) or
                                           left[expected_end - 1] != 0 or left[expected_end] != backing_marker):
            issues.append({"backing_onset_frame": expected_end, "expected_sample": backing_marker,
                           "pcm": list(left[expected_end - 1:expected_end + 1])})
        actual = tick_onsets[bisect_left(tick_onsets, start):bisect_left(tick_onsets, end)]
        scheduled_onsets.update(actual)
        tick_spacings.update(after - before for before, after in zip(actual, actual[1:]))
        if actual != expected:
            issues.append({"count_in": count_in, "expected_ticks": expected, "rendered_ticks": actual})
        else:
            peaks = [max(left[onset:stop]) for onset, stop in zip(actual, actual[1:] + [end])]
            expected_peaks = [tick_amplitude if n % ticks_per_beat == 0 else tick_amplitude // 2
                              for n in range(tick_count)]
            tick_peaks.update(peaks)
            if peaks != expected_peaks:
                issues.append({"count_in_accents": count_in, "expected_peaks": expected_peaks, "rendered_peaks": peaks})
        observed = [bisect_left(clock_frames, tick) for tick in actual]
        for before, after in zip(observed, observed[1:]):
            if after < len(clocks):
                tick_gaps_ms.append((clocks[after]["ns"] - clocks[before]["ns"]) / 1e6)
    if not count_ins:
        issues.append({"no_count_ins": True})
    unscheduled = sorted(set(tick_onsets) - scheduled_onsets)
    if unscheduled:
        issues.append({"ticks_outside_count_ins": unscheduled})

    def max_gap(selected):
        return round(max(selected, default=0), 2)

    def recovery_context(kind):
        events = [event for event in trace if event["type"] == kind]
        during_count_in = during_ticks = 0
        for event in events:
            for count_in in count_ins:
                if (count_in["ns"] <= event["ns"] and
                        count_in["start"] <= event["submitted"] < count_in["backing_start"]):
                    during_count_in += 1
                    during_ticks += event["submitted"] < count_in["last_tick_end"]
                    break
        return {"total": len(events), "during_count_in": during_count_in, "during_ticks": during_ticks,
                "first": events[0] if events else None}

    return {
        "audio": settings["audio"],
        "pcm": settings["pcm"],
        "count_ins": dict(Counter(item.get("phase", "unknown") for item in count_ins)),
        "ticks_per_count_in": sorted({item["ticks"] for item in count_ins}),
        "count_in_duration_frames": sorted({item["backing_start"] - item["start"] for item in count_ins}),
        "tick_spacing_frames": sorted(tick_spacings),
        "tick_peaks": sorted(tick_peaks, reverse=True),
        "observed_tick_spacing_ms": [round(min(tick_gaps_ms), 2), max_gap(tick_gaps_ms)] if tick_gaps_ms else [],
        "submitted_frames": expected_submit,
        "max_update_gap_ms": max_gap(ms for ms, _ in gaps),
        "max_playback_update_gap_ms": max_gap(ms for ms, phase in gaps
                                             if phase in ("demo", "count_in", "response")),
        "status_commands": status_commands,
        "boundary_taps": boundary_taps,
        "led_transitions": sum(event["type"] == "led" for event in trace),
        "simulated_starvations": recovery_context("simulated_starvation"),
        "alsa_recoveries": recovery_context("alsa_recovery"),
        "alsa_underruns": sum(event.get("underrun", False) for event in trace if event["type"] == "alsa_recovery"),
        "pcm_issues": issues,
    }


def read_recording(folder, name):
    with wave.open(str(folder / "fixtures" / name), "rb") as wav:
        return array.array("h", wav.readframes(wav.getnframes()))


def check_entish(folder, settings, trace, samples, issues):
    def frames(ms):
        return (ms * settings["rate"] + 500) // 1000

    def recording(name):
        return read_recording(folder, name) if name else array.array("h")

    red, teal, blue = 0x420000, 0x002040, 0x000042
    open_group = (None, (red, red))
    close_group = (None, (blue, blue))
    home = ("entish/whale_2_5.wav", (red, teal))
    water = ("entish/whale_2_2.wav", (teal, teal))
    expected = [open_group, home, water, close_group, open_group, water, close_group]
    signs = [event for event in trace if event["type"] == "clue_sign"]
    lights = [event for event in trace if event["type"] == "led"]
    reveals = [event for event in trace if event["type"] == "word_reveal"]
    learned = [event for event in trace if event["type"] == "word_learned"]
    if len(signs) != 2 * len(expected) or len(reveals) != 2 or len(learned) != 2:
        issues.append({"unexpected_entish_capture": {
            "signs": len(signs), "reveals": len(reveals), "learned": len(learned)}})
        return

    def check_audio(start, end, recorded):
        return samples[start * 2:end * 2] == recorded

    def silent(start, end):
        return 2 * end <= len(samples) and not any(samples[start * 2:end * 2])

    def sign_at(start, end, colours):
        changes = [event for event in lights if start <= event["audible"] < end]
        return (bool(changes) and all((event["first"], event["second"]) == colours for event in changes))

    for show in range(2):
        previous_end = None
        for index, (name, colours) in enumerate(expected):
            sign = signs[show * len(expected) + index]
            start, speech_end, end = sign["start"], sign["speech_end"], sign["end"]
            speech = recording(name)
            gap = frames(20 if index == 4 else 10)
            if previous_end is not None and (start - previous_end != gap or not silent(previous_end, start) or
                                             not sign_at(previous_end, start, (0, 0))):
                issues.append({"entish_clue_gap": sign})
            if (sign["index"] != index or speech_end - start != len(speech) // 2 or
                    end - start != max(frames(50), len(speech) // 2) or
                    not check_audio(start, speech_end, speech) or not silent(speech_end, end) or
                    not sign_at(start, end, colours)):
                issues.append({"entish_clue_sign": sign, "show": show + 1})
            previous_end = end

    spoken = [(sign["start"], sign["speech_end"]) for sign in signs]
    for reveal, word in zip(reveals, learned):
        name, colours = (home, water)[reveal["word"]]
        if (not check_audio(reveal["announcement"], reveal["announcement_end"], recording("announcement.wav")) or
                not silent(reveal["announcement_end"], reveal["sign"]) or
                not check_audio(reveal["sign"], reveal["gloss"], recording(name)) or
                not check_audio(reveal["gloss"], reveal["wave"], recording("gloss.wav")) or
                not sign_at(reveal["sign"], reveal["wave"], colours)):
            issues.append({"entish_word_reveal": reveal})
        if word["word"] != reveal["word"] or not reveal["wave"] <= word["audible"] < reveal["end"]:
            issues.append({"entish_word_learned_at_wrong_time": word, "reveal": reveal})
        spoken.append((reveal["announcement"], reveal["wave"]))
    for event in trace:
        if (event["type"] in ("simulated_starvation", "alsa_recovery") and
                any(start <= event["submitted"] < end for start, end in spoken)):
            issues.append({"entish_playback_queue_gap": event})


def check_rewards(folder, settings, trace, samples, issues):
    def frames(ms):
        return (ms * settings["rate"] + 500) // 1000

    rewards = [event for event in trace if event["type"] == "reward_audio"]
    reveals = [event for event in trace if event["type"] == "word_reveal"]
    reveal_phases = [event for event in trace if event["type"] == "phase" and event["phase"] == "reveal"]
    count_ins = [event for event in trace if event["type"] == "count_in"]
    if (len(rewards), len(reveals), len(reveal_phases), len(count_ins)) != (4, 4, 4, 8):
        issues.append({"unexpected_reward_capture": {
            "rewards": len(rewards), "reveals": len(reveals), "count_ins": len(count_ins)}})
        return

    backing = read_recording(folder, "backing.wav")
    vocal = read_recording(folder, "vocal.wav")
    announcement = read_recording(folder, "announcement.wav")
    lesson_frames = frames(1060) - frames(300)
    for event in count_ins:
        start = event["backing_start"]
        end = start + lesson_frames
        # Both recordings vary on the right channel. The backing alone is audible before the first note.
        first_note = frames(60)
        if (samples[2 * start:2 * (start + first_note)] != backing[2 * frames(300):2 * (frames(300) + first_note)] or
                samples[2 * start:2 * (end + 1):2] != backing[2 * frames(300):2 * frames(1060):2] + array.array("h", [0])):
            issues.append({"lesson_excerpt_changed": event})

    expected = [(100, 1660, 60, 125), (100, 1060, 100, 100),
                (300, 1660, 100, 100), (300, 1060, 100, 100)]
    for index, (start_ms, end_ms, backing_gain, vocal_gain) in enumerate(expected):
        reward, reveal = rewards[index], reveals[index]
        start, end = reward["start"], reward["end"]
        source_start, source_end = frames(start_ms), frames(end_ms)
        mix = array.array("h")
        for frame in range(source_start, source_end):
            remaining = source_end - frame
            for sample in (2 * frame, 2 * frame + 1):
                sung = vocal[sample]
                if remaining <= 64:
                    sung = int(sung * (remaining - 1) / 64)
                mix.append(int(backing[sample] * backing_gain / 100) + int(sung * vocal_gain / 100))
        if reward["round"] != index + 1 or end - start != source_end - source_start or samples[2 * start:2 * end] != mix:
            issues.append({"wrong_reward_excerpt_or_mix": reward})
        if (reveal["after"] != end or reveal_phases[index]["audible"] < end or
                reveal["announcement"] != end + frames(400) or
                any(samples[2 * end:2 * reveal["announcement"]]) or
                samples[2 * reveal["announcement"]:2 * reveal["announcement_end"]] != announcement):
            issues.append({"wrong_reward_reveal_boundary": {"reward": reward, "reveal": reveal}})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path, help="directory from server.py after it has stopped")
    parser.add_argument("--require-stable-count-in", action="store_true", help="fail on playback starvation during a count-in")
    parser.add_argument("--require-stable-ticks", action="store_true", help="fail on playback starvation before the last tick ends")
    args = parser.parse_args()
    settings, trace, samples = load_run(args.run)
    report = summarize(settings, trace, samples)
    if settings.get("fixture") == "entish":
        check_entish(args.run, settings, trace, samples, report["pcm_issues"])
    if settings.get("fixture") == "reward":
        check_rewards(args.run, settings, trace, samples, report["pcm_issues"])
    if settings.get("fixture") == "count-in-tail":
        count_ins = [event for event in trace if event["type"] == "count_in"]
        if len(count_ins) != 2:
            report["pcm_issues"].append({"expected_demo_and_attempt": len(count_ins)})
        else:
            demo, attempt = count_ins
            demo_end = demo["backing_start"] + settings["rate"] * 660 // 1000
            release_end = demo_end + settings["rate"] * 700 // 1000
            right = samples[1::2]
            if (not any(right[demo_end:release_end]) or attempt["start"] < release_end or
                    any(right[attempt["start"]:attempt["backing_start"]])):
                report["pcm_issues"].append({"demo_release_overlapped_count_in": attempt,
                                             "expected_release_end": release_end})
    print(json.dumps(report, indent=2))
    recovery = report["alsa_recoveries"]
    starvation = report["simulated_starvations"]
    return bool(report["pcm_issues"] or
                (args.require_stable_count_in and (recovery["during_count_in"] or starvation["during_count_in"])) or
                (args.require_stable_ticks and (recovery["during_ticks"] or starvation["during_ticks"])))


if __name__ == "__main__":
    sys.exit(main())
