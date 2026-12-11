#!/usr/bin/env python3
"""Verify metronome markers in the captured PCM and summarize controller timing."""

import argparse
import array
from bisect import bisect_left
from collections import Counter
import json
from pathlib import Path
import sys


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
    tick_onsets = []
    on = False
    for frame, sample in enumerate(samples[::2]):
        high = sample > 1000
        if high and not on:
            tick_onsets.append(frame)
        on = high

    scheduled_onsets = set()
    clock_frames = [event["audible"] for event in clocks]
    tick_gaps_ms = []
    for count_in in count_ins:
        start, end = count_in["start"], count_in["backing_start"]
        expected = [start + n * count_in["beat_frames"] for n in range(count_in["ticks"])]
        if end * 2 > len(samples):
            issues.append({"incomplete_count_in": count_in})
            continue
        actual = tick_onsets[bisect_left(tick_onsets, start):bisect_left(tick_onsets, end)]
        scheduled_onsets.update(actual)
        if actual != expected:
            issues.append({"count_in": count_in, "expected_ticks": expected, "rendered_ticks": actual})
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
                    last_tick_end = (count_in["backing_start"] - count_in["beat_frames"] + count_in["tick_frames"])
                    during_ticks += event["submitted"] < last_tick_end
                    break
        return {"total": len(events), "during_count_in": during_count_in, "during_ticks": during_ticks,
                "first": events[0] if events else None}

    return {
        "audio": settings["audio"],
        "pcm": settings["pcm"],
        "count_ins": dict(Counter(item.get("phase", "unknown") for item in count_ins)),
        "ticks_per_count_in": sorted({item["ticks"] for item in count_ins}),
        "tick_spacing_frames": sorted({item["beat_frames"] for item in count_ins}),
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path, help="directory from server.py after it has stopped")
    parser.add_argument("--require-stable-count-in", action="store_true", help="fail on playback starvation during a count-in")
    parser.add_argument("--require-stable-ticks", action="store_true", help="fail on playback starvation before the last tick ends")
    args = parser.parse_args()
    report = summarize(*load_run(args.run))
    print(json.dumps(report, indent=2))
    recovery = report["alsa_recoveries"]
    starvation = report["simulated_starvations"]
    return bool(report["pcm_issues"] or
                (args.require_stable_count_in and (recovery["during_count_in"] or starvation["during_count_in"])) or
                (args.require_stable_ticks and (recovery["during_ticks"] or starvation["during_ticks"])))


if __name__ == "__main__":
    sys.exit(main())
