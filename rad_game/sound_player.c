#define _CRT_SECURE_NO_WARNINGS

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__) && !(defined(ANIMAL_TALK_TEST) && defined(ANIMAL_TALK_TEST_SIMULATED))
#define SOUND_PLAYER_ALSA
#include <alsa/asoundlib.h>
#include <poll.h>
#include <stddef.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#include "sound_player.h"

#ifdef ANIMAL_TALK_TEST
#include "animal_talk_test.h"
#endif

enum
{
    CHANNELS = 2,
    INTERACTIVE_BUFFER_MS = 40,
    MAX_BUFFER_MS = 160,
    RENDER_BUFFER_FRAMES = SOUND_PLAYER_SAMPLE_RATE * INTERACTIVE_BUFFER_MS / 1000,
    CLIP_CACHE_FRAMES = 4096,
    MAX_SOURCE_FRAME_BYTES = 6,
    MAX_NOTE_VOICES = 8,
    MAX_QUEUED_NOTES = 128,
    FULL_GAIN = 32768,
    EFFECT_HISTORY_FRAMES = SOUND_PLAYER_SAMPLE_RATE * MAX_BUFFER_MS / 1000
};

struct SoundClip
{
    struct SoundClip* next;
    FILE* file;
    char* path;
    long data_offset;
    unsigned int rate;
    unsigned int channels;
    unsigned int sample_bytes;
    uint64_t input_frames;
    uint64_t output_frames;
    uint64_t cache_start;
    size_t cached_frames;
    int read_failed;
    int16_t cache[CLIP_CACHE_FRAMES * CHANNELS];
};

static SoundClip* clips;

static struct Voice
{
    struct SoundPlayerCue immediate;
    const struct SoundPlayerCue* cues;
    int count;
} voices[SOUND_VOICE_COUNT];

static struct SoundPlayerNote
{
    struct SoundPlayerCue cue;
    struct SoundPlayerEnvelope envelope;
    uint64_t end_frame;
    uint64_t tag_end_frame;
} notes[MAX_QUEUED_NOTES];
static int note_count;

static unsigned int backing_shift;
static unsigned int effect_history[EFFECT_HISTORY_FRAMES];

static struct
{
#ifdef SOUND_PLAYER_ALSA
    snd_pcm_t* handle;
    snd_pcm_uframes_t capacity;
#endif
    int16_t* buffer;
    int max_buffer_frames;
    int pending_frames;
    int pending_offset;
    int queued_frames;
    uint64_t frames_written;
    uint64_t started_at_ns;
    uint64_t buffer_through;
} playback;

static void render_audio(int16_t* output, int frames);
static void remember_effects(uint64_t first, int frames);

#ifdef SOUND_PLAYER_ALSA
static int game_socket = -1;

/* Keep the abstract name bound even when the optional player is down.
 * A restarted player can detect the game until ALSA closes or we exit. */
static void request_game_audio(void)
{
    const struct sockaddr_un game = { .sun_family = AF_UNIX, .sun_path = "\0led-controller.game" };
    const struct sockaddr_un player = { .sun_family = AF_UNIX, .sun_path = "\0led-controller.spotify" };
    game_socket = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (game_socket < 0)
        return;
    if (bind(game_socket, (const struct sockaddr*)&game,
             offsetof(struct sockaddr_un, sun_path) + sizeof("led-controller.game")) < 0)
    {
        perror("SoundPlayer game socket");
        close(game_socket);
        game_socket = -1;
        return;
    }
    if (connect(game_socket, (const struct sockaddr*)&player,
                offsetof(struct sockaddr_un, sun_path) + sizeof("led-controller.spotify")) < 0)
        return;

    struct pollfd ready = { .fd = game_socket, .events = POLLIN };
    char reply;
    if (poll(&ready, 1, 2000) <= 0 || read(game_socket, &reply, 1) != 1 || reply != 'R')
        fprintf(stderr, "SoundPlayer handoff unconfirmed, trying ALSA directly\n");
}
#endif

static void close_playback(void)
{
#ifdef SOUND_PLAYER_ALSA
    if (playback.handle)
    {
        snd_pcm_drop(playback.handle);
        snd_pcm_close(playback.handle);
    }
    if (game_socket >= 0)
    {
        close(game_socket);
        game_socket = -1;
    }
#endif
    free(playback.buffer);
    memset(&playback, 0, sizeof(playback));
}

int SoundPlayer_init(const char* device, uint64_t now_ns, unsigned int buffer_ms)
{
    if (playback.buffer)
        return 1;

    if (buffer_ms < INTERACTIVE_BUFFER_MS)
        buffer_ms = INTERACTIVE_BUFFER_MS;
    if (buffer_ms > MAX_BUFFER_MS)
        buffer_ms = MAX_BUFFER_MS;
    int capacity = SOUND_PLAYER_SAMPLE_RATE * buffer_ms / 1000;
#ifdef SOUND_PLAYER_ALSA
    const char* pcm_name = device ? device : "default:CARD=sndrpihifiberry";
    if (strstr(pcm_name, "CARD=sndrpihifiberry"))
        request_game_audio();
    int error;
    for (int attempt = 0; ; ++attempt)
    {
        error = snd_pcm_open(&playback.handle, pcm_name, SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);
        /* Chromium's audio worker may outlive its launcher briefly. */
        if (error != -EBUSY || game_socket < 0 || attempt == 25)
            break;
        usleep(10000);
    }
    if (error < 0)
    {
        playback.handle = NULL;
        fprintf(stderr, "SoundPlayer open %s: %s\n", pcm_name, snd_strerror(error));
        close_playback();
        return 0;
    }

    snd_pcm_uframes_t buffer_frames;
    snd_pcm_uframes_t period_frames;
    error = snd_pcm_set_params(playback.handle, SND_PCM_FORMAT_S16_LE,
                               SND_PCM_ACCESS_RW_INTERLEAVED, CHANNELS,
                               SOUND_PLAYER_SAMPLE_RATE, 0, buffer_ms * 1000);
    if (error >= 0)
        error = snd_pcm_get_params(playback.handle, &buffer_frames, &period_frames);
    if (error >= 0)
    {
        snd_pcm_sw_params_t* params;
        snd_pcm_sw_params_alloca(&params);
        error = snd_pcm_sw_params_current(playback.handle, params);
        if (error >= 0)
            error = snd_pcm_sw_params_set_start_threshold(playback.handle, params, 1);
        if (error >= 0)
            error = snd_pcm_sw_params(playback.handle, params);
    }
    if (error < 0)
    {
        fprintf(stderr, "SoundPlayer configure %s: %s\n", pcm_name, snd_strerror(error));
        close_playback();
        return 0;
    }
    playback.capacity = buffer_frames;
    if ((snd_pcm_uframes_t)capacity > buffer_frames)
        capacity = buffer_frames;
#ifdef DEBUG_SOUND
    fprintf(stderr, "SoundPlayer %s: buffer=%lu period=%lu capacity=%d frames\n",
            pcm_name, (unsigned long)buffer_frames, (unsigned long)period_frames, capacity);
#endif
#else
    (void)device;
#endif

    playback.buffer = malloc(RENDER_BUFFER_FRAMES * CHANNELS * sizeof(*playback.buffer));
    if (!playback.buffer)
    {
        fprintf(stderr, "SoundPlayer could not allocate its PCM buffer\n");
        close_playback();
        return 0;
    }
    playback.max_buffer_frames = capacity;
    playback.started_at_ns = now_ns;
    return 1;
}

void SoundPlayer_buffer_through(uint64_t end_frame)
{
    playback.buffer_through = end_frame;
}

static int target_queue_frames(void)
{
    uint64_t audible = SoundPlayer_audible_frame();
    uint64_t target = playback.buffer_through > audible ? playback.buffer_through - audible : 0;
    if (target < RENDER_BUFFER_FRAMES)
        target = RENDER_BUFFER_FRAMES;
    return target < (uint64_t)playback.max_buffer_frames ? (int)target : playback.max_buffer_frames;
}

#ifdef SOUND_PLAYER_ALSA
static int recover_playback(int error)
{
#ifdef ANIMAL_TALK_TEST
    AnimalTalkTest_trace("alsa_recovery", "\"error\":%d,\"underrun\":%s,\"submitted\":%llu",
                         error, error == -EPIPE ? "true" : "false", (unsigned long long)playback.frames_written);
#endif
    if (error == -EAGAIN || error == -EINTR)
        return -EAGAIN;

    if (error == -EPIPE)
    {
        fprintf(stderr, "SoundPlayer PCM underrun, refilling\n");
        playback.queued_frames = 0;
        return snd_pcm_prepare(playback.handle);
    }

    if (error == -ESTRPIPE)
    {
        int result = snd_pcm_resume(playback.handle);
        if (result == -EAGAIN)
            return result;
        if (result < 0)
        {
            playback.queued_frames = 0;
            return snd_pcm_prepare(playback.handle);
        }
        return 0;
    }
    return error;
}
#endif

static int read_playback_queue(uint64_t now_ns, int* available)
{
#ifdef SOUND_PLAYER_ALSA
    (void)now_ns;
    snd_pcm_sframes_t writable;
    snd_pcm_sframes_t queued;
    int error = snd_pcm_avail_delay(playback.handle, &writable, &queued);
    if (error < 0)
    {
        error = recover_playback(error);
        if (!error)
            error = snd_pcm_avail_delay(playback.handle, &writable, &queued);
    }
    if (error == -EAGAIN || error == -EINTR)
    {
        *available = 0;
        return 1;
    }
    if (error < 0)
    {
        fprintf(stderr, "SoundPlayer PCM status: %s\n", snd_strerror(error));
        return 0;
    }
    /* Hardware latency is useful for alignment. Fill against ring occupancy. */
    playback.queued_frames = queued > INT_MAX ? INT_MAX : queued > 0 ? (int)queued : 0;
    int target = target_queue_frames();
    snd_pcm_sframes_t refill_frames = writable -
        (snd_pcm_sframes_t)(playback.capacity - target);
    *available = refill_frames > target ? target : refill_frames > 0 ? (int)refill_frames : 0;
#else
    uint64_t elapsed_us = (now_ns - playback.started_at_ns) / 1000;
    uint64_t consumed = elapsed_us * SOUND_PLAYER_SAMPLE_RATE / 1000000;
#ifdef ANIMAL_TALK_TEST
    if (playback.frames_written && consumed > playback.frames_written)
        AnimalTalkTest_trace("simulated_starvation", "\"missing\":%llu,\"submitted\":%llu",
                             (unsigned long long)(consumed - playback.frames_written),
                             (unsigned long long)playback.frames_written);
#endif
    playback.queued_frames = consumed < playback.frames_written ?
        (int)(playback.frames_written - consumed) : 0;
    *available = target_queue_frames() - playback.queued_frames;
#endif
    return 1;
}

static int submit_playback_frames(int frames)
{
#ifdef SOUND_PLAYER_ALSA
    const int16_t* samples = playback.buffer + playback.pending_offset * CHANNELS;
    snd_pcm_sframes_t written = snd_pcm_writei(playback.handle, samples, frames);
    if (written == -EPIPE || written == -ESTRPIPE)
    {
        int error = recover_playback((int)written);
        written = error ? error : snd_pcm_writei(playback.handle, samples, frames);
    }
    if (written == -EAGAIN || written == -EINTR)
        return 0;
    if (written < 0)
        fprintf(stderr, "SoundPlayer PCM write: %s\n", snd_strerror((int)written));
    return (int)written;
#else
    return frames;
#endif
}

/* The renderer is called only when there are no unsubmitted frames left. */
int SoundPlayer_update(uint64_t now_ns)
{
    int available;
    if (!playback.buffer)
        return 0;
    if (!read_playback_queue(now_ns, &available))
    {
        close_playback();
        return 0;
    }

    int budget = available;
    int written = 0;
    while (budget > 0)
    {
        int pending = playback.pending_frames - playback.pending_offset;
        if (!pending)
        {
            pending = budget < RENDER_BUFFER_FRAMES ? budget : RENDER_BUFFER_FRAMES;
            render_audio(playback.buffer, pending);
            playback.pending_frames = pending;
            playback.pending_offset = 0;
        }

        int count = pending < budget ? pending : budget;
        int sent = submit_playback_frames(count);
        if (sent < 0)
        {
            close_playback();
            return 0;
        }
        if (!sent)
            break;
#ifdef ANIMAL_TALK_TEST
        AnimalTalkTest_pcm(playback.buffer + playback.pending_offset * CHANNELS, sent);
        AnimalTalkTest_trace("submit", "\"first\":%llu,\"frames\":%d,\"queued_before\":%d",
                             (unsigned long long)playback.frames_written, sent, playback.queued_frames);
#endif
        remember_effects(playback.frames_written, sent);
        playback.frames_written += sent;
        playback.pending_offset += sent;
        playback.queued_frames += sent;
        written += sent;
        budget -= sent;
        if (sent < count)
            break;
    }
#ifdef DEBUG_SOUND
    fprintf(stderr, "SoundPlayer PCM: available=%d queued=%d written=%d pending=%d frames\n",
            available, playback.queued_frames, written,
            playback.pending_frames - playback.pending_offset);
#else
    (void)written;
#endif
    return 1;
}

static uint32_t little_endian(const unsigned char* bytes, int size)
{
    uint32_t value = 0;
    for (int i = 0; i < size; ++i)
        value |= (uint32_t)bytes[i] << (8 * i);
    return value;
}

static FILE* open_clip_file(const char* path)
{
    FILE* file = fopen(path, "rb");
#ifndef __linux__
    if (!file)
    {
        char parent[512];
        int length = snprintf(parent, sizeof(parent), "../%s", path);
        if (length >= 0 && (size_t)length < sizeof(parent))
            file = fopen(parent, "rb");
    }
#endif
    return file;
}

static int read_wav_info(SoundClip* clip)
{
    FILE* file = clip->file;
    unsigned char header[12];
    if (fread(header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header, "RIFF", 4) || memcmp(header + 8, "WAVE", 4))
        return 0;

    uint32_t riff_bytes = little_endian(header + 4, 4);
    if (riff_bytes < 4)
        return 0;
    uint64_t riff_end = (uint64_t)riff_bytes + 8;
    uint32_t data_bytes = 0;
    int has_format = 0;
    unsigned char chunk[8];
    long position;
    while ((position = ftell(file)) >= 0 && (uint64_t)position + sizeof(chunk) <= riff_end &&
           fread(chunk, 1, sizeof(chunk), file) == sizeof(chunk))
    {
        uint32_t bytes = little_endian(chunk + 4, 4);
        uint64_t payload = (uint64_t)position + sizeof(chunk);
        uint64_t next = payload + bytes + (bytes & 1);
        if (payload + bytes > riff_end || next > LONG_MAX)
            return 0;

        if (!memcmp(chunk, "fmt ", 4))
        {
            unsigned char format[16];
            if (bytes < sizeof(format) || fread(format, 1, sizeof(format), file) != sizeof(format) ||
                little_endian(format, 2) != 1)
                return 0;

            clip->channels = little_endian(format + 2, 2);
            clip->rate = little_endian(format + 4, 4);
            unsigned int bits = little_endian(format + 14, 2);
            if ((clip->channels != 1 && clip->channels != 2) || !clip->rate ||
                (bits != 16 && bits != 24))
                return 0;
            clip->sample_bytes = bits / 8;
            if (little_endian(format + 12, 2) != clip->channels * clip->sample_bytes)
                return 0;
            has_format = 1;
        }
        else if (!memcmp(chunk, "data", 4))
        {
            clip->data_offset = (long)payload;
            data_bytes = bytes;
        }

        if (has_format && data_bytes)
            break;
        if (fseek(file, (long)next, SEEK_SET))
            return 0;
    }

    if (!has_format || !data_bytes)
        return 0;
    unsigned int frame_bytes = clip->sample_bytes * clip->channels;
    if (data_bytes % frame_bytes)
        return 0;
    clip->input_frames = data_bytes / frame_bytes;
    clip->output_frames = (clip->input_frames * SOUND_PLAYER_SAMPLE_RATE + clip->rate - 1) / clip->rate;
    return clip->output_frames != 0;
}

static int read_clip_frame(SoundClip* clip, uint64_t frame, int16_t stereo[CHANNELS])
{
    if (frame >= clip->input_frames || clip->read_failed)
        return 0;
    if (frame < clip->cache_start || frame - clip->cache_start >= clip->cached_frames)
    {
        unsigned int frame_bytes = clip->sample_bytes * clip->channels;
        uint64_t available = clip->input_frames - frame;
        size_t count = available < CLIP_CACHE_FRAMES ? (size_t)available : CLIP_CACHE_FRAMES;
        unsigned char bytes[CLIP_CACHE_FRAMES * MAX_SOURCE_FRAME_BYTES];
        uint64_t offset = (uint64_t)clip->data_offset + frame * frame_bytes;
        if (offset > LONG_MAX || fseek(clip->file, (long)offset, SEEK_SET) ||
            fread(bytes, frame_bytes, count, clip->file) != count)
        {
            clip->read_failed = 1;
            fprintf(stderr, "SoundPlayer cannot read PCM frames from %s\n", clip->path);
            return 0;
        }
        for (size_t i = 0; i < count; ++i)
        {
            const unsigned char* input = bytes + i * frame_bytes + clip->sample_bytes - 2;
            clip->cache[i * CHANNELS] = (int16_t)little_endian(input, 2);
            clip->cache[i * CHANNELS + 1] = clip->channels == 1 ?
                clip->cache[i * CHANNELS] : (int16_t)little_endian(input + clip->sample_bytes, 2);
        }
        clip->cache_start = frame;
        clip->cached_frames = count;
    }

    size_t cached = (size_t)(frame - clip->cache_start) * CHANNELS;
    stereo[0] = clip->cache[cached];
    stereo[1] = clip->cache[cached + 1];
    return 1;
}

SoundClip* SoundPlayer_load_clip(const char* path)
{
    for (SoundClip* clip = clips; clip; clip = clip->next)
        if (!strcmp(clip->path, path))
            return clip;

    SoundClip* clip = calloc(1, sizeof(*clip));
    if (!clip)
        return NULL;
    size_t path_bytes = strlen(path) + 1;
    clip->path = malloc(path_bytes);
    if (clip->path)
        memcpy(clip->path, path, path_bytes);
    clip->file = open_clip_file(path);
    if (!clip->path || !clip->file || !read_wav_info(clip))
    {
        fprintf(stderr, "SoundPlayer cannot load PCM WAV %s\n", path);
        if (clip->file)
            fclose(clip->file);
        free(clip->path);
        free(clip);
        return NULL;
    }
    int16_t first_frame[CHANNELS];
    if (!read_clip_frame(clip, 0, first_frame))
    {
        fclose(clip->file);
        free(clip->path);
        free(clip);
        return NULL;
    }

    clip->next = clips;
    clips = clip;
    return clip;
}

uint64_t SoundPlayer_clip_frames(SoundClip* clip)
{
    return clip ? clip->output_frames : 0;
}

static uint64_t cue_end(const struct SoundPlayerCue* cue)
{
    if (!cue->clip || cue->clip_start_frame >= cue->clip->output_frames)
        return cue->start_frame;
    if (cue->end_frame)
    {
        uint64_t natural_end = cue->start_frame + (cue->clip->output_frames - cue->clip_start_frame);
        return cue->loop || cue->end_frame < natural_end ? cue->end_frame : natural_end;
    }
    return cue->loop ? UINT64_MAX : cue->start_frame + (cue->clip->output_frames - cue->clip_start_frame);
}

static const struct SoundPlayerCue* cue_at(enum SoundVoice voice, uint64_t position)
{
    const struct Voice* track = &voices[voice];
    // Find the latest cue that has started, including when it has already ended.
    int first = 0, last = track->count;
    while (first < last)
    {
        int middle = first + (last - first) / 2;
        if (track->cues[middle].start_frame <= position)
            first = middle + 1;
        else
            last = middle;
    }
    const struct SoundPlayerCue* cue = first ? &track->cues[first - 1] : NULL;
    return cue && position < cue_end(cue) ? cue : NULL;
}

static void render_clip(const struct SoundPlayerCue* cue, uint64_t position, int16_t stereo[CHANNELS])
{
    if (!cue)
        return;

    SoundClip* clip = cue->clip;
    uint64_t offset = position - cue->start_frame;
    if (cue->loop)
        offset %= clip->output_frames - cue->clip_start_frame;
    uint64_t native_position = (cue->clip_start_frame + offset) * clip->rate;
    uint64_t frame = native_position / SOUND_PLAYER_SAMPLE_RATE;
    unsigned int fraction = native_position % SOUND_PLAYER_SAMPLE_RATE;
    if (!read_clip_frame(clip, frame, stereo) || !fraction || frame + 1 >= clip->input_frames)
        return;

    int16_t next[CHANNELS];
    if (read_clip_frame(clip, frame + 1, next))
    {
        for (int channel = 0; channel < CHANNELS; ++channel)
        {
            int32_t difference = next[channel] - stereo[channel];
            stereo[channel] += (int32_t)((int64_t)difference * fraction / SOUND_PLAYER_SAMPLE_RATE);
        }
    }
}

static int note_gate_gain(const struct SoundPlayerNote* note, uint64_t age)
{
    const struct SoundPlayerEnvelope* envelope = &note->envelope;
    if (age < envelope->attack_frames)
        return (int)(age * FULL_GAIN / envelope->attack_frames);
    age -= envelope->attack_frames;
    int sustain = (int)envelope->sustain_percent * FULL_GAIN / 100;
    if (age < envelope->decay_frames)
        return FULL_GAIN - (int)(age * (FULL_GAIN - sustain) / envelope->decay_frames);
    return sustain;
}

static int note_gain(const struct SoundPlayerNote* note, uint64_t position)
{
    const struct SoundPlayerCue* cue = &note->cue;
    uint64_t age = position - cue->start_frame;
    int gain;
    if (position < cue->end_frame)
        gain = note_gate_gain(note, age);
    else
    {
        uint64_t gate = cue->end_frame - cue->start_frame;
        uint64_t remaining = note->envelope.release_frames - (position - cue->end_frame);
        gain = (int)(remaining * note_gate_gain(note, gate) / note->envelope.release_frames);
    }
    return gain * (int)note->envelope.gain_percent / 100;
}

static void mix_clip(const struct SoundPlayerCue* cue, uint64_t position, int gain, int mix[CHANNELS])
{
    if (!cue || !gain)
        return;
    int16_t stereo[CHANNELS] = {0};
    render_clip(cue, position, stereo);
    for (int channel = 0; channel < CHANNELS; ++channel)
    {
        int sample = stereo[channel] * gain / FULL_GAIN;
        mix[channel] += sample * cue->gain_percent / 100;
    }
}

static void render_audio(int16_t* output, int frames)
{
    int mix[RENDER_BUFFER_FRAMES][CHANNELS];
    uint64_t first = playback.frames_written;
    for (int i = 0; i < frames; ++i)
    {
        uint64_t position = first + i;
        const struct SoundPlayerCue* effect = cue_at(SOUND_EFFECT, position);
        const struct SoundPlayerCue* backing_cue = cue_at(SOUND_BACKING, position);
        int16_t backing[CHANNELS] = {0};
        render_clip(backing_cue, position, backing);
        unsigned int shift = effect ? backing_shift : 0;
        int backing_gain = backing_cue ? backing_cue->gain_percent : 0;
        mix[i][0] = (backing[0] >> shift) * backing_gain / 100;
        mix[i][1] = (backing[1] >> shift) * backing_gain / 100;

        int gain = FULL_GAIN;
        if (effect && effect->end_frame)
        {
            uint64_t remaining = cue_end(effect) - position;
            if (remaining <= 64)
                gain = FULL_GAIN * ((int)remaining - 1) / 64;
        }
        mix_clip(effect, position, gain, mix[i]);
    }

    /* Render a span per note so same-pitch retriggers can share a clip
     * without evicting each other's cached blocks on every sample.
     */
    uint64_t last = first + frames;
    for (int j = 0; j < note_count && notes[j].cue.start_frame < last; ++j)
    {
        const struct SoundPlayerNote* note = &notes[j];
        uint64_t start = note->cue.start_frame > first ? note->cue.start_frame : first;
        uint64_t end = note->end_frame < last ? note->end_frame : last;
        for (uint64_t position = start; position < end; ++position)
            mix_clip(&note->cue, position, note_gain(note, position), mix[position - first]);
    }

    for (int i = 0; i < frames; ++i)
    {
        for (int channel = 0; channel < CHANNELS; ++channel)
        {
            int mixed = mix[i][channel];
            if (mixed > INT16_MAX)
                mixed = INT16_MAX;
            if (mixed < INT16_MIN)
                mixed = INT16_MIN;
            output[i * CHANNELS + channel] = (int16_t)mixed;
        }
    }
}

static void remember_effects(uint64_t first, int frames)
{
    for (int i = 0; i < frames; ++i)
    {
        uint64_t position = first + i;
        const struct SoundPlayerCue* cue = cue_at(SOUND_EFFECT, position);
        unsigned int tag = cue ? cue->tag : 0;
        /* Only the newest note can light a pad, up to its visual cutoff. */
        for (int j = note_count - 1; j >= 0; --j)
        {
            const struct SoundPlayerNote* note = &notes[j];
            if (note->cue.start_frame > position)
                continue;
            if (position < note->tag_end_frame && position < note->end_frame && note->cue.tag)
                tag = note->cue.tag;
            break;
        }
        effect_history[position % EFFECT_HISTORY_FRAMES] = tag;
    }
}

static void discard_pending_audio(void)
{
    playback.pending_frames = 0;
    playback.pending_offset = 0;
}

void SoundPlayer_schedule(enum SoundVoice voice, const struct SoundPlayerCue* cues, int count)
{
    voices[voice].cues = cues;
    voices[voice].count = count;
    /* The next block is rendered again from the first unsubmitted frame. */
    discard_pending_audio();
}

int SoundPlayer_queue_note(struct SoundPlayerCue cue, const struct SoundPlayerEnvelope* envelope, uint64_t tag_end_frame)
{
    uint64_t first = SoundPlayer_next_frame();
    if (!envelope || !cue.clip || cue.start_frame < first || cue.end_frame <= cue.start_frame || cue.loop ||
        tag_end_frame < cue.start_frame || tag_end_frame > cue.end_frame ||
        envelope->sustain_percent > 100 || envelope->gain_percent > 100 ||
        (note_count && cue.start_frame < notes[note_count - 1].cue.start_frame))
        return 0;

    uint64_t release_end = cue.end_frame + envelope->release_frames;
    uint64_t clip_frames = SoundPlayer_clip_frames(cue.clip);
    if (release_end < cue.end_frame || cue.clip_start_frame > clip_frames ||
        release_end - cue.start_frame > clip_frames - cue.clip_start_frame)
        return 0;

    int remaining = 0;
    for (int i = 0; i < note_count; ++i)
        if (notes[i].end_frame > first)
            notes[remaining++] = notes[i];
    note_count = remaining;
    if (note_count == MAX_QUEUED_NOTES)
        return 0;

    int active = 0, oldest = -1, releasing = -1;
    for (int i = 0; i < note_count; ++i)
    {
        if (notes[i].end_frame <= cue.start_frame)
            continue;
        ++active;
        if (oldest < 0)
            oldest = i;
        if (notes[i].cue.end_frame <= cue.start_frame &&
            (releasing < 0 || notes[i].end_frame < notes[releasing].end_frame))
            releasing = i;
    }
    /* Keep each onset. At capacity reclaim the release nearest its end,
     * or the oldest held note when all eight are still held.
     */
    if (active >= MAX_NOTE_VOICES)
        notes[releasing >= 0 ? releasing : oldest].end_frame = cue.start_frame;
    notes[note_count++] = (struct SoundPlayerNote){cue, *envelope, release_end, tag_end_frame};
    discard_pending_audio();
    return 1;
}

uint64_t SoundPlayer_notes_end(void)
{
    uint64_t end = 0;
    for (int i = 0; i < note_count; ++i)
        if (notes[i].end_frame > end)
            end = notes[i].end_frame;
    return end;
}

#ifdef ANIMAL_TALK_TEST
int AnimalTalkTest_pending_notes(void)
{
    uint64_t audible = SoundPlayer_audible_frame();
    int pending = 0;
    for (int i = 0; i < note_count; ++i)
        pending += notes[i].end_frame > audible;
    return pending;
}
#endif

void SoundPlayer_clear_notes(void)
{
    note_count = 0;
    discard_pending_audio();
}

void SoundPlayer_play(enum SoundVoice voice, SoundClip* clip, int loop)
{
    struct SoundPlayerCue* cue = &voices[voice].immediate;
    *cue = (struct SoundPlayerCue){clip, SoundPlayer_next_frame(), 0, loop, 0, 0, 100};
    SoundPlayer_schedule(voice, cue, clip ? 1 : 0);
}

void SoundPlayer_set_effect_backing_shift(unsigned int shift)
{
    backing_shift = shift < 15 ? shift : 15;
}

uint64_t SoundPlayer_audible_frame(void)
{
    uint64_t queued = playback.queued_frames;
    return queued < playback.frames_written ? playback.frames_written - queued : 0;
}

uint64_t SoundPlayer_next_frame(void)
{
    return playback.frames_written;
}

int SoundPlayer_voice_playing(enum SoundVoice voice)
{
    if (!playback.buffer || !voices[voice].count)
        return 0;
    const struct SoundPlayerCue* last = &voices[voice].cues[voices[voice].count - 1];
    return last->clip && SoundPlayer_audible_frame() < cue_end(last);
}

uint64_t SoundPlayer_played_frames(enum SoundVoice voice)
{
    uint64_t audible = SoundPlayer_audible_frame();
    const struct Voice* track = &voices[voice];
    for (int i = track->count - 1; i >= 0; --i)
    {
        const struct SoundPlayerCue* cue = &track->cues[i];
        if (audible >= cue->start_frame)
        {
            uint64_t end = cue_end(cue);
            return (audible < end ? audible : end) - cue->start_frame;
        }
    }
    return 0;
}

unsigned int SoundPlayer_audible_tag(void)
{
    int queued = playback.queued_frames;
    if (queued <= 0 || (uint64_t)queued > playback.frames_written || queued > EFFECT_HISTORY_FRAMES)
        return 0;
    return effect_history[SoundPlayer_audible_frame() % EFFECT_HISTORY_FRAMES];
}

void SoundPlayer_destruct(void)
{
    close_playback();
    memset(voices, 0, sizeof(voices));
    memset(effect_history, 0, sizeof(effect_history));
    note_count = 0;
    backing_shift = 0;
    while (clips)
    {
        SoundClip* clip = clips;
        clips = clip->next;
        fclose(clip->file);
        free(clip->path);
        free(clip);
    }
}
