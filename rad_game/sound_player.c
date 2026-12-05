#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __linux__
#include <alsa/asoundlib.h>
#else
#include "faketime.h"
#endif

#include "sound_player.h"

enum
{
    CHANNELS = 2,
    SAMPLED_LATENCY_US = 40000,
    SAMPLED_NOTE_HISTORY = 4 * (SOUND_PLAYER_SAMPLE_RATE / 25)
};

struct SampledTrack
{
    int16_t* samples;
    unsigned int frames;
};

static struct
{
    struct SampledTrack backing;
    struct SampledTrack* notes;
    int note_count;
    int note_index;
    int ready;
    uint64_t lead_start;
    uint64_t lead_end;
    int queued_notes[SAMPLED_NOTE_HISTORY];
} sampled_loop;

static struct
{
#ifdef __linux__
    snd_pcm_t* handle;
    snd_pcm_uframes_t capacity;
#endif
    int16_t* buffer;
    int target_frames;
    int pending_frames;
    int pending_offset;
    int queued_frames;
    int end_of_stream;
    uint64_t frames_written;
    uint64_t started_at_ns;
} playback;

struct SoundEffect
{
    int16_t* data;
    int frames;
    int position;
};

static enum { IDLE, SONG, EFFECT_ONLY } legacy_mode;
static unsigned int legacy_latency_us = SAMPLED_LATENCY_US;
static uint64_t song_start_ns;
static FILE* song;
static int is_looped;
static char queued_file[255];
static struct SoundEffect effects[SE_N_EFFECTS];
static enum ESoundEffects current_effect = SE_N_EFFECTS;

static const char* const effect_files[SE_N_EFFECTS] =
{
    "sound/reward1_1.wav", //SE_Reward01
    "sound/rewardnotif2_1.wav", //SE_Reward02
    "sound/reward2_2.wav", //SE_Reward03
    "sound/rewardnotif3_1.wav", //SE_Reward04
    "sound/playerOne.wav",
    "sound/playerTwo.wav",
    "sound/playerThree.wav",
    "sound/playerFour.wav",
    "sound/get_ready.wav",
    "sound/press_start.wav",
    "sound/level_failed.wav",
    "sound/level_cleared.wav",
    "sound/you_win.wav",
    "sound/m3_bullet_fire.wav",
    "sound/m3_ball_impact.wav",
    "sound/m3_jewels_crash_1.wav",
    "sound/m3_jewels_crash_2.wav",
    "sound/m3_jewels_crash_3.wav",
    "sound/m3_tick.wav",
    "sound/m3_fanfare.wav"
};

static uint64_t monotonic_ns(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC_RAW, &now);
    return (uint64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

static void reset_playback_timeline(uint64_t now_ns)
{
    playback.pending_frames = 0;
    playback.pending_offset = 0;
    playback.end_of_stream = 0;
    playback.frames_written = 0;
    playback.started_at_ns = now_ns;
}

static void close_playback(int drain)
{
#ifdef __linux__
    if (playback.handle)
    {
        if (drain)
        {
            snd_pcm_nonblock(playback.handle, 0);
            snd_pcm_drain(playback.handle);
        }
        else
            snd_pcm_drop(playback.handle);
        snd_pcm_close(playback.handle);
    }
#else
    (void)drain;
#endif
    free(playback.buffer);
    memset(&playback, 0, sizeof(playback));
}

static int open_playback(const char* device, unsigned int latency_us, uint64_t now_ns)
{
    if (playback.buffer)
        return 1;

    int target = (int)((uint64_t)SOUND_PLAYER_SAMPLE_RATE * latency_us / 1000000);
    if (!target)
        target = 1;
#ifdef __linux__
    const char* pcm_name = device ? device : "default:CARD=sndrpihifiberry";
    int error = snd_pcm_open(&playback.handle, pcm_name, SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);
    if (error < 0)
    {
        playback.handle = NULL;
        fprintf(stderr, "SoundPlayer open %s: %s\n", pcm_name, snd_strerror(error));
        return 0;
    }

    snd_pcm_uframes_t buffer_frames;
    snd_pcm_uframes_t period_frames;
    error = snd_pcm_set_params(playback.handle, SND_PCM_FORMAT_S16_LE,
                               SND_PCM_ACCESS_RW_INTERLEAVED, CHANNELS,
                               SOUND_PLAYER_SAMPLE_RATE, 0, latency_us);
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
        close_playback(0);
        return 0;
    }
    playback.capacity = buffer_frames;
    if ((snd_pcm_uframes_t)target > buffer_frames)
        target = buffer_frames;
#ifdef DEBUG_SOUND
    fprintf(stderr, "SoundPlayer %s: buffer=%lu period=%lu target=%d frames\n",
            pcm_name, (unsigned long)buffer_frames, (unsigned long)period_frames, target);
#endif
#else
    (void)device;
#endif

    playback.buffer = malloc((size_t)target * CHANNELS * sizeof(*playback.buffer));
    if (!playback.buffer)
    {
        fprintf(stderr, "SoundPlayer could not allocate its PCM buffer\n");
        close_playback(0);
        return 0;
    }
    playback.target_frames = target;
    reset_playback_timeline(now_ns);
    return 1;
}

#ifdef __linux__
static int recover_playback(int error)
{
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
#ifdef __linux__
    (void)now_ns;
    snd_pcm_sframes_t writable;
    snd_pcm_sframes_t queued;
    int error = snd_pcm_avail_delay(playback.handle, &writable, &queued);
    if (error == -EPIPE && playback.end_of_stream)
    {
        /* The final submitted frames have played. */
        playback.queued_frames = 0;
        *available = 0;
        return 1;
    }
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
    snd_pcm_sframes_t refill_frames = writable -
        (snd_pcm_sframes_t)(playback.capacity - playback.target_frames);
    *available = refill_frames > playback.target_frames ?
        playback.target_frames : refill_frames > 0 ? (int)refill_frames : 0;
    playback.queued_frames = queued > INT_MAX ? INT_MAX : queued > 0 ? (int)queued : 0;
#else
    uint64_t elapsed_us = (now_ns - playback.started_at_ns) / 1000;
    uint64_t consumed = elapsed_us * SOUND_PLAYER_SAMPLE_RATE / 1000000;
    playback.queued_frames = consumed < playback.frames_written ?
        (int)(playback.frames_written - consumed) : 0;
    *available = playback.target_frames - playback.queued_frames;
#endif
    return 1;
}

static int submit_playback_frames(int frames)
{
#ifdef __linux__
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
static int refill_playback(uint64_t now_ns, int (*render)(int16_t*, int),
                           void (*on_write)(uint64_t, int))
{
    int available;
    if (!read_playback_queue(now_ns, &available))
        return 0;

    int budget = available;
    int written = 0;
    while (budget > 0)
    {
        int pending = playback.pending_frames - playback.pending_offset;
        if (!pending)
        {
            if (playback.end_of_stream)
                break;
            pending = render(playback.buffer, budget);
            playback.pending_frames = pending;
            playback.pending_offset = 0;
            if (!pending)
            {
                playback.end_of_stream = 1;
                break;
            }
        }

        int count = pending < budget ? pending : budget;
        int sent = submit_playback_frames(count);
        if (sent < 0)
            return 0;
        if (!sent)
            break;
        if (on_write)
            on_write(playback.frames_written, sent);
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

/* Rhythm games lower the backing for effects. Sampled loops pass a zero shift. */
static int16_t mix_sample(int backing, int lead, int backing_shift)
{
    int value = (backing >> backing_shift) + lead;
    if (value > INT16_MAX)
        value = INT16_MAX;
    if (value < INT16_MIN)
        value = INT16_MIN;
    return (int16_t)value;
}

static void finish_legacy_playback(int drain)
{
    if (song)
    {
        fclose(song);
        song = NULL;
    }
    current_effect = SE_N_EFFECTS;
    legacy_mode = IDLE;
    close_playback(drain);
}

static FILE* open_song(const char* filename)
{
    FILE* file = fopen(filename, "rb");
    if (file && !fseek(file, 44, SEEK_SET))
        return file;
    if (file)
        fclose(file);
    fprintf(stderr, "SoundPlayer cannot open %s\n", filename);
    return NULL;
}

static void start_playing(const char* filename, int loop)
{
    if (song)
        fclose(song);
    song = open_song(filename);
    if (!song || !open_playback(NULL, legacy_latency_us, monotonic_ns()))
    {
        finish_legacy_playback(0);
        return;
    }
    is_looped = loop;
    queued_file[0] = 0;
    song_start_ns = monotonic_ns();
    reset_playback_timeline(song_start_ns);
    legacy_mode = SONG;
    printf("Starting to play song %s\n", filename);
}

void SoundPlayer_start(char* filename)
{
    start_playing(filename, 0);
}

void SoundPlayer_start_looped(char* filename)
{
    start_playing(filename, 1);
}

void SoundPlayer_queue_looped(char* filename)
{
    is_looped = 1;
    snprintf(queued_file, sizeof(queued_file), "%s", filename);
}

enum ESoundEffects SoundPlayer_get_current_effect(void)
{
    return current_effect;
}

static int read_song(int16_t* output, int frames)
{
    int filled = 0;
    while (filled < frames)
    {
        int count = (int)fread(output + filled * CHANNELS, CHANNELS * sizeof(*output),
                               frames - filled, song);
        filled += count;
        if (filled == frames || !is_looped || ferror(song))
            break;

        if (queued_file[0])
        {
            FILE* next_song = open_song(queued_file);
            queued_file[0] = 0;
            if (next_song)
            {
                fclose(song);
                song = next_song;
                continue;
            }
        }
        if (fseek(song, 44, SEEK_SET))
            break;
        /* Even a short loop can span several wraps. Stop on an empty file. */
        count = (int)fread(output + filled * CHANNELS, CHANNELS * sizeof(*output),
                           frames - filled, song);
        if (!count)
            break;
        filled += count;
    }
    return filled;
}

static int render_legacy_audio(int16_t* output, int frames)
{
    int count = legacy_mode == SONG ? read_song(output, frames) : 0;
    if (current_effect == SE_N_EFFECTS)
        return count;

    struct SoundEffect* effect = &effects[current_effect];
    int effect_frames = effect->frames - effect->position;
    if (effect_frames > frames)
        effect_frames = frames;
    if (effect_frames > count)
    {
        memset(output + count * CHANNELS, 0, (effect_frames - count) * CHANNELS * sizeof(*output));
        if (!count && legacy_mode == SONG)
        {
            fclose(song);
            song = NULL;
            legacy_mode = EFFECT_ONLY;
        }
        count = effect_frames;
    }

    for (int i = 0; i < effect_frames * CHANNELS; ++i)
        output[i] = mix_sample(output[i], effect->data[effect->position * CHANNELS + i], 2);
    effect->position += effect_frames;
    if (effect->position == effect->frames)
        current_effect = SE_N_EFFECTS;
    return count;
}

long SoundPlayer_play(enum ESoundEffects new_effect)
{
    if (sampled_loop.ready)
        return -1;

    uint64_t now = monotonic_ns();
    if (new_effect != SE_N_EFFECTS)
    {
        current_effect = new_effect;
        effects[current_effect].position = 0;
        playback.end_of_stream = 0;
        if (legacy_mode == IDLE)
        {
            if (!open_playback(NULL, legacy_latency_us, now))
            {
                current_effect = SE_N_EFFECTS;
                return -1;
            }
            reset_playback_timeline(now);
            legacy_mode = EFFECT_ONLY;
        }
    }

    if (legacy_mode == IDLE)
        return -1;
    if (!refill_playback(now, render_legacy_audio, NULL) ||
        (playback.end_of_stream && !playback.queued_frames))
    {
        finish_legacy_playback(0);
        return -1;
    }
    if (legacy_mode == EFFECT_ONLY)
        return -2;

    /* Rhythm'n'Dance song offsets are calibrated against elapsed microseconds. */
    uint64_t elapsed_us = (now - song_start_ns) / 1000;
    return elapsed_us > LONG_MAX ? LONG_MAX : (long)elapsed_us;
}

void SoundPlayer_stop(void)
{
    if (legacy_mode != IDLE)
        finish_legacy_playback(1);
}

static void load_effects(void)
{
    const int max_frames = 4 * SOUND_PLAYER_SAMPLE_RATE;
    int16_t* samples = malloc(max_frames * CHANNELS * sizeof(*samples));
    if (!samples)
        return;
    for (int i = 0; i < SE_N_EFFECTS; ++i)
    {
        FILE* file = open_song(effect_files[i]);
        if (!file)
            continue;
        int frames = (int)fread(samples, CHANNELS * sizeof(*samples), max_frames, file);
        fclose(file);
        if (!frames)
            continue;

        size_t bytes = frames * CHANNELS * sizeof(*samples);
        effects[i].data = malloc(bytes);
        if (!effects[i].data)
            continue;
        memcpy(effects[i].data, samples, bytes);
        effects[i].frames = frames;
    }
    free(samples);
}

void SoundPlayer_init(int frame_time)
{
    legacy_latency_us = frame_time > 0 ? 2U * (unsigned int)frame_time : SAMPLED_LATENCY_US;
    open_playback(NULL, legacy_latency_us, monotonic_ns());
    load_effects();
}

void SoundPlayer_destruct(void)
{
    finish_legacy_playback(0);
    for (int i = 0; i < SE_N_EFFECTS; ++i)
        free(effects[i].data);
    memset(effects, 0, sizeof(effects));
    free(sampled_loop.backing.samples);
    for (int i = 0; i < sampled_loop.note_count; ++i)
        free(sampled_loop.notes[i].samples);
    free(sampled_loop.notes);
    memset(&sampled_loop, 0, sizeof(sampled_loop));
}

static uint32_t little_endian(const unsigned char* bytes)
{
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
           (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static int load_sampled_track(struct SampledTrack* track, const char* path)
{
    FILE* file = fopen(path, "rb");
#ifndef __linux__
    if (!file)
    {
        char parent_path[256];
        int length = snprintf(parent_path, sizeof(parent_path), "../%s", path);
        if (length >= 0 && (size_t)length < sizeof(parent_path))
            file = fopen(parent_path, "rb");
    }
#endif
    if (!file)
        return 0;

    /* The offline renderer produces canonical stereo signed 16-bit PCM WAV. */
    unsigned char header[44];
    if (fread(header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header, "RIFF", 4) || memcmp(header + 8, "WAVEfmt ", 8) ||
        little_endian(header + 16) != 16 || little_endian(header + 20) != 0x00020001 ||
        little_endian(header + 24) != SOUND_PLAYER_SAMPLE_RATE || little_endian(header + 32) != 0x00100004 ||
        memcmp(header + 36, "data", 4))
    {
        fclose(file);
        return 0;
    }

    uint32_t bytes = little_endian(header + 40);
    if (!bytes || bytes % 4 || bytes > 32 * SOUND_PLAYER_SAMPLE_RATE * 4)
    {
        fclose(file);
        return 0;
    }
    int16_t* samples = malloc(bytes);
    int ok = samples && fread(samples, 1, bytes, file) == bytes;
    fclose(file);
    if (!ok)
    {
        free(samples);
        return 0;
    }
    track->samples = samples;
    track->frames = bytes / 4;
    return 1;
}

static int sample_at_frame(uint64_t position)
{
    if (position < sampled_loop.lead_start || position >= sampled_loop.lead_end)
        return 0;
    return sampled_loop.note_index + 1;
}

static int render_sampled_audio(int16_t* output, int frames)
{
    for (int i = 0; i < frames; ++i)
    {
        uint64_t position = playback.frames_written + i;
        size_t backing_frame = position % sampled_loop.backing.frames;
        int part = sample_at_frame(position);
        for (int channel = 0; channel < CHANNELS; ++channel)
        {
            int16_t value = sampled_loop.backing.samples[backing_frame * CHANNELS + channel];
            if (part)
            {
                const struct SampledTrack* note = &sampled_loop.notes[part - 1];
                uint64_t note_frame = position - sampled_loop.lead_start;
                if (note_frame < note->frames)
                {
                    int lead = note->samples[note_frame * CHANNELS + channel];
                    uint64_t remaining = sampled_loop.lead_end - position;
                    /* Release over the final 64 frames without extending the beat. */
                    if (remaining <= 64)
                        lead = lead * ((int)remaining - 1) / 64;
                    value = mix_sample(value, lead, 0);
                }
            }
            output[i * CHANNELS + channel] = value;
        }
    }
    return frames;
}

static void remember_submitted_notes(uint64_t first, int frames)
{
    for (int i = 0; i < frames; ++i)
    {
        uint64_t position = first + i;
        sampled_loop.queued_notes[position % SAMPLED_NOTE_HISTORY] = sample_at_frame(position);
    }
}

int SoundPlayer_start_sampled_loop(const char* backing_path, const char* const* note_paths,
                                   int note_count, unsigned int beat_frames,
                                   const char* pcm_device, uint64_t now_ns)
{
    if (playback.buffer || sampled_loop.notes || note_count <= 0 || !beat_frames)
        return 0;
    if (!load_sampled_track(&sampled_loop.backing, backing_path) ||
        sampled_loop.backing.frames % beat_frames)
    {
        fprintf(stderr, "SoundPlayer requires a beat-aligned backing track in %s\n", backing_path);
        SoundPlayer_destruct();
        return 0;
    }
    sampled_loop.notes = calloc(note_count, sizeof(*sampled_loop.notes));
    if (!sampled_loop.notes)
    {
        SoundPlayer_destruct();
        return 0;
    }
    sampled_loop.note_count = note_count;
    for (int i = 0; i < note_count; ++i)
    {
        if (!load_sampled_track(&sampled_loop.notes[i], note_paths[i]) ||
            sampled_loop.notes[i].frames < beat_frames)
        {
            fprintf(stderr, "SoundPlayer requires at least one beat in %s\n", note_paths[i]);
            SoundPlayer_destruct();
            return 0;
        }
    }
    if (!open_playback(pcm_device, SAMPLED_LATENCY_US, now_ns))
    {
        SoundPlayer_destruct();
        return 0;
    }
    sampled_loop.ready = 1;
    return 1;
}

uint64_t SoundPlayer_next_sampled_frame(void)
{
    return playback.frames_written;
}

void SoundPlayer_trigger_sample(int note_index, uint64_t start_frame, uint64_t end_frame)
{
    if (!sampled_loop.ready || note_index < 0 || note_index >= sampled_loop.note_count)
        return;
    sampled_loop.note_index = note_index;
    sampled_loop.lead_start = start_frame;
    sampled_loop.lead_end = end_frame;
    /* The next block is rendered again from the first unsubmitted frame. */
    playback.pending_frames = 0;
    playback.pending_offset = 0;
}

int SoundPlayer_play_sampled_loop(uint64_t now_ns)
{
    if (!sampled_loop.ready)
        return -1;
    if (!refill_playback(now_ns, render_sampled_audio, remember_submitted_notes))
    {
        sampled_loop.ready = 0;
        close_playback(0);
        return -1;
    }

    int queued = playback.queued_frames;
    if (queued <= 0 || (uint64_t)queued > playback.frames_written || queued > SAMPLED_NOTE_HISTORY)
        return 0;
    uint64_t audible = playback.frames_written - queued;
    return sampled_loop.queued_notes[audible % SAMPLED_NOTE_HISTORY];
}
