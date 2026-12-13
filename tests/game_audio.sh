#!/bin/bash
# Run from the repository root on Linux. Isolate abstract sockets from the real player.
set -eu
work=$(mktemp -d)
trap 'rm -f "$work/probe" "$work/asound.conf"; rmdir "$work"' EXIT
cat > "$work/asound.conf" <<'EOF'
pcm.!default {
    @args [ CARD ]
    @args.CARD { type string }
    type null
}
pcm.null { type null }
EOF
gcc -Wall -Wextra -Werror -Iinclude rad_game/sound_player.c -x c - -lasound -lm -o "$work/probe" <<'EOF'
#include <assert.h>
#include <stdio.h>
#include "sound_player.h"
int main(void)
{
    assert(SoundPlayer_init("null", 0, 0));
    SoundPlayer_destruct();
    assert(SoundPlayer_init(NULL, 0, 0));
    puts("open");
    fflush(stdout);
    getchar();
    SoundPlayer_destruct();
    // A failed open must also release the game socket.
    assert(!SoundPlayer_init("missing:CARD=sndrpihifiberry", 0, 0));
    return 0;
}
EOF
unshare -Urn env ALSA_CONFIG_PATH="$work/asound.conf" python3 - "$work/probe" <<'PY'
import select
import socket
import subprocess
import sys
import time

probe = sys.argv[1]
# Optional service missing.
subprocess.run([probe], stdin=subprocess.DEVNULL, check=True, timeout=1)
with socket.socket(socket.AF_UNIX) as server:
    server.bind(b'\0led-controller.spotify')
    server.listen()
    server.settimeout(4)
    for mode in ('ready', 'crash', 'timeout'):
        start = time.monotonic()
        child = subprocess.Popen([probe], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        try:
            client, name = server.accept()
            with client:
                client.settimeout(4)
                assert name == b'\0led-controller.game'
                if mode != 'timeout':
                    client.sendall(b'R')
                assert select.select([child.stdout], [], [], 4)[0]
                assert child.stdout.readline() == b'open\n'
                if mode == 'timeout':
                    assert time.monotonic() - start >= 1.9
                if mode == 'crash':
                    child.kill()
                else:
                    child.stdin.close()
                assert client.recv(1) == b''
            if mode != 'crash':
                failed, name = server.accept()
                with failed:
                    failed.settimeout(2)
                    failed.sendall(b'R')
                    assert failed.recv(1) == b''
                assert child.wait(timeout=2) == 0
            print(mode, 'passed')
        finally:
            if child.poll() is None:
                child.kill()
            child.wait()
PY
