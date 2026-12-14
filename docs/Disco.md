# Disco audio inputs

Select **Music** in Tree controls. Each time Music starts it uses **Line In**.
Choose another input while Music is active.

| Button | Controller message | Behaviour |
|---|---|---|
| Line In (3.5 mm) | `mode?line` | Read the HiFiBerry ADC. |
| Digital | `mode?digital` | Read only players using the Disco ALSA output. With no stream the lights go dark. |
| Auto | `mode?auto` | Start on Line In. Digital frames take priority, including silence. Return to Line In after 1.5 seconds without frames. |

Use one digital player at a time. Other audio sources, including the Spotify
SDK, use their existing playback paths. The plugin does not mix players or
arbitrate access to the DAC. Stop local playback before launching an audio game.

## Local playback on the Pi

Build with `scons` from the controller root. This also builds
`libasound_module_pcm_disco.so` against the host ALSA library. The controller
normally runs as root and creates `/run/led-disco.sock` with group `audio`.
The player must have access to that socket and the sound card.

Select **Music → Digital** or **Music → Auto** and run

```sh
cd ~/LED_controller
sh sound/disco-play /path/to/music.wav
```

For another ALSA client running on the host, set `ALSA_PLUGIN_DIR` to the
absolute controller directory and `ALSA_CONFIG_PATH` to the absolute path of
`sound/disco.conf` for that process only. Select the PCM named `disco`.
Use a short playback buffer (the helper requests 80 ms with 20 ms periods).
The mirror sees audio when the application writes it, so a large playback
buffer can put the lights ahead of the sound.

The outer ALSA plug converts the source to 48 kHz stereo S16_LE. The
playback plugin copies frames to the DAC and makes a best-effort copy
to a local datagram socket. A missing or full receiver drops visualization
data without blocking playback. The controller drains up to eight 1,024-frame
blocks per LED tick. It resets the tempo tracker when the input changes.
The line input retries on device errors. There is no system-wide ALSA change.

## Tests

Run `bash tests/disco.sh` from the repository root on the Pi with SoX,
Python 3 and ALSA utilities installed. This generates WAVs, checks the PCM
copy, tests mode switching and silence, and runs aubio against a memory LED
strip. Audio goes to a file or the ALSA null device. Add `--line-in` to
exercise the physical ADC while it is free.

For isolated tests set `DISCO_SOCKET` to a private socket path in **both**
processes and `DISCO_PCM` to an alternate ALSA capture device in the controller.
