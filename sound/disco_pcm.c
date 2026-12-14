/* Optional ALSA playback mirror. Playback never waits for the light controller. */
#include <alsa/asoundlib.h>
#include <alsa/pcm_external.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "disco_input.h"

struct DiscoTap
{
    snd_pcm_extplug_t pcm;
    struct sockaddr_un destination;
    int fd;
};

static snd_pcm_sframes_t transfer(snd_pcm_extplug_t* pcm,
    const snd_pcm_channel_area_t* dst, snd_pcm_uframes_t dst_offset,
    const snd_pcm_channel_area_t* src, snd_pcm_uframes_t src_offset,
    snd_pcm_uframes_t frames)
{
    struct DiscoTap* tap = pcm->private_data;
    int error = snd_pcm_areas_copy(dst, dst_offset, src, src_offset,
                                   DISCO_CHANNELS, frames, SND_PCM_FORMAT_S16_LE);
    if (error < 0)
        return error;
    int16_t block[DISCO_FRAMES * DISCO_CHANNELS];
    snd_pcm_channel_area_t areas[] = {{block, 0, 32}, {block, 16, 32}};
    for (snd_pcm_uframes_t i = 0; tap->fd >= 0 && i < frames; i += DISCO_FRAMES)
    {
        snd_pcm_uframes_t count = frames - i;
        if (count > DISCO_FRAMES)
            count = DISCO_FRAMES;
        if (snd_pcm_areas_copy(areas, 0, dst, dst_offset + i, DISCO_CHANNELS,
                               count, SND_PCM_FORMAT_S16_LE) < 0)
            break;
        if (sendto(tap->fd, block, count * DISCO_CHANNELS * sizeof(*block), MSG_DONTWAIT,
                   (struct sockaddr*)&tap->destination, sizeof(tap->destination)) < 0)
            break;
    }
    return frames;
}

static int configure(snd_pcm_extplug_t* pcm, snd_pcm_hw_params_t* params)
{
    (void)pcm;
    unsigned int rate;
    return snd_pcm_hw_params_get_rate(params, &rate, NULL) == 0 && rate == DISCO_RATE ? 0 : -EINVAL;
}

static int release(snd_pcm_extplug_t* pcm)
{
    struct DiscoTap* tap = pcm->private_data;
    if (tap->fd >= 0)
        close(tap->fd);
    free(tap);
    return 0;
}

static const snd_pcm_extplug_callback_t callbacks = {
    .transfer = transfer, .close = release, .hw_params = configure
};

SND_PCM_PLUGIN_DEFINE_FUNC(disco)
{
    snd_config_t* slave;
    if (stream != SND_PCM_STREAM_PLAYBACK || snd_config_search(conf, "slave", &slave) < 0)
        return -EINVAL;
    struct DiscoTap* tap = calloc(1, sizeof(*tap));
    if (!tap)
        return -ENOMEM;
    tap->pcm.version = SND_PCM_EXTPLUG_VERSION;
    tap->pcm.name = "Disco playback mirror";
    tap->pcm.callback = &callbacks;
    tap->pcm.private_data = tap;
    tap->fd = -1;
    const char* path = getenv("DISCO_SOCKET");
    if (!path)
        path = DISCO_SOCKET;
    if (strlen(path) < sizeof(tap->destination.sun_path))
    {
        tap->destination.sun_family = AF_UNIX;
        strcpy(tap->destination.sun_path, path);
        tap->fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    }
    int error = snd_pcm_extplug_create(&tap->pcm, name, root, slave, stream, mode);
    if (error < 0)
    {
        release(&tap->pcm);
        return error;
    }
    snd_pcm_extplug_t* pcm = &tap->pcm;
    error = snd_pcm_extplug_set_param(pcm, SND_PCM_EXTPLUG_HW_FORMAT, SND_PCM_FORMAT_S16_LE);
    if (error >= 0)
        error = snd_pcm_extplug_set_param(pcm, SND_PCM_EXTPLUG_HW_CHANNELS, DISCO_CHANNELS);
    if (error >= 0)
        error = snd_pcm_extplug_set_slave_param(pcm, SND_PCM_EXTPLUG_HW_FORMAT, SND_PCM_FORMAT_S16_LE);
    if (error >= 0)
        error = snd_pcm_extplug_set_slave_param(pcm, SND_PCM_EXTPLUG_HW_CHANNELS, DISCO_CHANNELS);
    if (error < 0)
    {
        snd_pcm_extplug_delete(pcm);
        return error;
    }
    *pcmp = pcm->pcm;
    return 0;
}
SND_PCM_PLUGIN_SYMBOL(disco);
