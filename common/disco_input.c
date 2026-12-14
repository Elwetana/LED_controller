#include "disco_input.h"

#ifdef __linux__
#include <alsa/asoundlib.h>
#include <errno.h>
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static enum DiscoMode selected;
static snd_pcm_t* line;
static int receiver = -1;
static struct sockaddr_un address;
static uint64_t retry_ns, digital_until;
static int16_t packet[DISCO_FRAMES * DISCO_CHANNELS];
static int remaining, offset, filled, changed;

static void close_line(void)
{
    if (line)
        snd_pcm_close(line);
    line = NULL;
    retry_ns = 0;
    filled = 0;
}

void DiscoInput_close(void)
{
    close_line();
    if (receiver >= 0)
    {
        close(receiver);
        unlink(address.sun_path);
        receiver = -1;
    }
    digital_until = 0;
    remaining = 0;
    changed = 1;
}

void DiscoInput_select(enum DiscoMode mode)
{
    DiscoInput_close();
    selected = mode;
    if (mode == DISCO_LINE)
        return;

    const char* path = getenv("DISCO_SOCKET");
    if (!path)
        path = DISCO_SOCKET;
    if (strlen(path) >= sizeof(address.sun_path))
        return;
    address.sun_family = AF_UNIX;
    strcpy(address.sun_path, path);
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
    {
        perror("Disco socket");
        return;
    }
    /* The receiver owns this path in /run. Recover a stale socket after a crash. */
    struct stat info;
    if (!lstat(path, &info) && S_ISSOCK(info.st_mode) && info.st_uid == geteuid())
        unlink(path);
    if (bind(fd, (struct sockaddr*)&address, sizeof(address)) < 0)
    {
        perror("Disco bind");
        close(fd);
        return;
    }
    receiver = fd;
    struct group* audio = getgrnam("audio");
    if (audio && chown(path, -1, audio->gr_gid) < 0)
        perror("Disco audio group");
    if (chmod(path, 0660) < 0)
        perror("Disco socket permissions");
}

static int read_line(int16_t* stereo, uint64_t now_ns)
{
    if (now_ns < retry_ns)
        return 0;
    int error;
    if (!line)
    {
        const char* pcm = getenv("DISCO_PCM");
        if (!pcm)
            pcm = "plughw:CARD=sndrpihifiberry,DEV=0";
        error = snd_pcm_open(&line, pcm, SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK);
        if (error < 0)
        {
            line = NULL;
            goto failed;
        }
        error = snd_pcm_set_params(line, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                                   DISCO_CHANNELS, DISCO_RATE, 1, 100000);
        if (error >= 0)
            error = snd_pcm_start(line);
        if (error < 0)
            goto failed;
    }
    error = snd_pcm_readi(line, stereo + DISCO_CHANNELS * filled, DISCO_FRAMES - filled);
    if (error == -EAGAIN || error == -EINTR)
        return 0;
    if (error < 0)
    {
        filled = 0;
        changed = 1;
        if (error == -EPIPE && snd_pcm_prepare(line) >= 0 && snd_pcm_start(line) >= 0)
            return 0;
        goto failed;
    }
    filled += error;
    return filled == DISCO_FRAMES;

failed:
    fprintf(stderr, "Disco line input: %s\n", snd_strerror(error));
    close_line();
    changed = 1;
    retry_ns = now_ns + 2000000000ULL;
    return 0;
}

int DiscoInput_read(int16_t* stereo, uint64_t now_ns, int* reset)
{
    /* Datagram sizes follow the playback application's writes, not aubio's hop. */
    for (int n = 0; receiver >= 0 && n < 16; ++n)
    {
        if (!remaining)
        {
            ssize_t bytes = recv(receiver, packet, sizeof(packet), MSG_TRUNC);
            if (bytes < 0)
                break;
            if (!bytes || bytes > (ssize_t)sizeof(packet) || bytes % 4)
                continue;
            if (now_ns >= digital_until)
            {
                close_line();
                changed = 1;
            }
            digital_until = now_ns + 1500000000ULL;
            remaining = bytes / 4;
            offset = 0;
        }
        int frames = DISCO_FRAMES - filled;
        if (frames > remaining)
            frames = remaining;
        memcpy(stereo + filled * DISCO_CHANNELS, packet + offset * DISCO_CHANNELS,
               frames * DISCO_CHANNELS * sizeof(*stereo));
        offset += frames;
        filled += frames;
        remaining -= frames;
        if (filled == DISCO_FRAMES)
            break;
    }
    if (digital_until && now_ns >= digital_until && !remaining)
    {
        digital_until = 0;
        filled = 0;
        changed = 1;
    }
    if (digital_until || selected == DISCO_DIGITAL)
    {
        if (filled != DISCO_FRAMES)
            return 0;
    }
    else if (!read_line(stereo, now_ns))
        return 0;
    filled = 0;
    *reset = changed;
    changed = 0;
    return 1;
}
#else
void DiscoInput_select(enum DiscoMode mode) { (void)mode; }
void DiscoInput_close(void) {}
int DiscoInput_read(int16_t* stereo, uint64_t now_ns, int* reset)
{
    (void)stereo;
    (void)now_ns;
    (void)reset;
    return 0;
}
#endif
