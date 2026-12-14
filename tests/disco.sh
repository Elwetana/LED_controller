#!/bin/bash
# Run from the repository root on the Pi. No LED hardware or speakers required.
set -euo pipefail
scons -Q
dir=$(mktemp -d)
trap 'rm -f "$dir"/{probe,switch,copy.raw,sample.wav,mono.wav,file.conf,null.conf,disco.sock}; rmdir "$dir"' EXIT
gcc -O2 -Wall -Wextra -Werror -Iinclude -I/home/pi/rpi_ws281x -o "$dir/probe" \
    tests/disco_probe.c common/{disco_source,disco_input,common_source,colours}.o \
    -Wl,-rpath,/usr/local/lib -L/usr/local/lib -laubio -lasound -lm
export DISCO_SOCKET="$dir/disco.sock"
gcc -Wall -Wextra -Werror -Iinclude tests/disco_switch.c common/disco_input.o -lasound -o "$dir/switch"
"$dir/switch"
export ALSA_PLUGIN_DIR="$PWD"
sed 's|"plughw:CARD=sndrpihifiberry,DEV=0"|"null"|' sound/disco.conf > "$dir/null.conf"
sed 's|slave.pcm "null"|slave.pcm { type file slave.pcm "null" file "copy.raw" format "raw" }|' "$dir/null.conf" > "$dir/file.conf"
cd "$dir"
sox -n -r 48000 -b 16 -c 2 sample.wav synth 2 sine 220 vol 0.02 fade 0.02 2 0.02
sox sample.wav -r 44100 -c 1 mono.wav
# With no reader, the entire signal must still reach the output unmodified.
ALSA_CONFIG_PATH="$dir/file.conf" aplay -q -D disco -F 20000 -B 80000 sample.wav
python3 - <<'PY'
import wave
with wave.open('sample.wav') as wav:
    samples = wav.readframes(wav.getnframes())
with open('copy.raw','rb') as f:
    assert f.read(len(samples)) == samples
    assert not any(f.read())
PY
# Pace the mono WAV because the null output has no hardware clock.
./probe 'mode?digital' &
pid=$!
for i in {1..100}; do test -S "$DISCO_SOCKET" && break; sleep .01; done
test -S "$DISCO_SOCKET"
python3 - <<'PY' | ALSA_CONFIG_PATH="$dir/null.conf" aplay -q -D disco -F 20000 -B 80000
import sys, time
with open('mono.wav', 'rb') as wav:
    start = time.monotonic()
    while data := wav.read(1764):  # 20 ms of 44.1 kHz mono S16
        sys.stdout.buffer.write(data)
        sys.stdout.buffer.flush()
        time.sleep(max(0, start + wav.tell() / 88200 - time.monotonic()))
PY
wait "$pid"
test ! -e "$DISCO_SOCKET"
if [[ ${1:-} == --line-in ]]; then
    ./probe 'mode?line'
    ./probe 'mode?auto' &
    pid=$!
    sleep .3
    ALSA_CONFIG_PATH="$dir/null.conf" aplay -q -D disco -F 20000 -B 80000 sample.wav
    sleep .3
    grep -q '^closed' /proc/asound/sndrpihifiberry/pcm0c/sub0/status
    sleep 1.6
    grep -q "owner_pid *: $pid" /proc/asound/sndrpihifiberry/pcm0c/sub0/status
    wait "$pid"
fi
