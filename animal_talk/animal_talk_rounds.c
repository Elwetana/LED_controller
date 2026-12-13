#define _CRT_SECURE_NO_WARNINGS

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "animal_talk_fields.h"
#include "animal_talk_rounds.h"
#include "ini.h"

struct RoundEntry
{
    struct AnimalTalkRound round;
    int start_ms;
    int end_ms;
    int reward_start_ms;
    int reward_end_ms;
    int tolerance_ms;
};

struct RoundReader
{
    struct AnimalTalkRounds* rounds;
    int legacy_round;
    int count;
    int attack_ms;
    int decay_ms;
    int release_ms;
    int sustain_percent;
    int gain_percent;
    struct RoundEntry entries[ANIMAL_TALK_MAX_ROUNDS];
};

static int read_integer(const char* text, int min, int max, int* value)
{
    char* end;
    errno = 0;
    long parsed = strtol(text, &end, 10);
    if (text == end || errno || parsed < min || parsed > max || *skip_field_space(end))
        return 0;
    *value = (int)parsed;
    return 1;
}

static uint64_t ms_to_frames(uint64_t ms)
{
    return (ms * SOUND_PLAYER_SAMPLE_RATE + 500) / 1000;
}

static int read_instrument(struct RoundReader* reader, const char* name, const char* value)
{
    if (!strcmp(name, "attack_ms"))
        return reader->attack_ms < 0 && read_integer(value, 0, 60000, &reader->attack_ms);
    if (!strcmp(name, "decay_ms"))
        return reader->decay_ms < 0 && read_integer(value, 0, 60000, &reader->decay_ms);
    if (!strcmp(name, "release_ms"))
        return reader->release_ms < 0 && read_integer(value, 0, 60000, &reader->release_ms);
    if (!strcmp(name, "sustain_percent"))
        return reader->sustain_percent < 0 && read_integer(value, 0, 100, &reader->sustain_percent);
    if (!strcmp(name, "gain_percent"))
        return reader->gain_percent < 0 && read_integer(value, 0, 100, &reader->gain_percent);
    return 0;
}

static int read_wav_path(char* path, size_t size, const char* value)
{
    if (*path || !*value || strlen(value) >= size)
        return 0;
    strcpy(path, value);
    return 1;
}

static int get_pitch(struct AnimalTalkRounds* rounds, const char* name)
{
    size_t length = strlen(name);
    if (!length || length >= ANIMAL_TALK_PITCH_NAME_SIZE ||
        strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_+#-") != length)
        return -1;
    for (int i = 0; i < rounds->pitch_count; ++i)
        if (!strcmp(rounds->pitches[i].name, name))
            return i;
    if (rounds->pitch_count == ANIMAL_TALK_MAX_PITCHES)
        return -1;
    int pitch = rounds->pitch_count++;
    strcpy(rounds->pitches[pitch].name, name);
    return pitch;
}

static int read_pitch_wav(struct AnimalTalkRounds* rounds, const char* name, const char* value)
{
    int index = get_pitch(rounds, name);
    if (index < 0)
        return 0;
    struct AnimalTalkPitch* pitch = &rounds->pitches[index];
    return read_wav_path(pitch->wav, sizeof(pitch->wav), value);
}

static int read_note(struct AnimalTalkRounds* rounds, struct AnimalTalkRound* round, const char* value)
{
    char name[ANIMAL_TALK_PITCH_NAME_SIZE];
    char offset[INI_MAX_LINE], duration[INI_MAX_LINE];
    if (round->note_count >= ANIMAL_TALK_MAX_NOTES ||
        !read_comma_field(&value, name, sizeof(name)) ||
        !read_comma_field(&value, offset, sizeof(offset)) ||
        !read_comma_field(&value, duration, sizeof(duration)) || value)
        return 0;

    int pitch = get_pitch(rounds, name);
    int offset_ms, duration_ms;
    if (pitch < 0 || !read_integer(offset, 0, INT_MAX, &offset_ms) ||
        !read_integer(duration, 1, INT_MAX, &duration_ms))
        return 0;

    struct AnimalTalkNote* note = &round->notes[round->note_count++];
    note->pitch = pitch;
    note->offset_frames = ms_to_frames(offset_ms);
    note->duration_frames = ms_to_frames((uint64_t)offset_ms + duration_ms) - note->offset_frames;
    return 1;
}

static struct RoundEntry* get_round(struct RoundReader* reader, int number)
{
    for (int i = 0; i < reader->count; ++i)
        if (reader->entries[i].round.number == number)
            return &reader->entries[i];

    if (reader->count >= ANIMAL_TALK_MAX_ROUNDS)
        return NULL;
    struct RoundEntry* entry = &reader->entries[reader->count++];
    entry->round.number = number;
    entry->round.reward_backing_gain_percent = entry->round.reward_vocal_gain_percent = -1;
    entry->start_ms = entry->end_ms = entry->tolerance_ms = -1;
    entry->reward_start_ms = entry->reward_end_ms = -1;
    return entry;
}

static int read_config(void* user, const char* section, const char* name, const char* value)
{
    struct RoundReader* reader = user;
    if (!strcmp(section, "instrument"))
        return read_instrument(reader, name, value);
    if (!strcmp(section, "notes"))
        return read_pitch_wav(reader->rounds, name, value);
    if (!strcmp(section, "animal_talk"))
    {
        /* Older configs set a preferred round. Selection now uses difficulty and file order. */
        return !strcmp(name, "round") && !reader->legacy_round &&
               read_integer(value, 1, INT_MAX, &reader->legacy_round);
    }

    if (strncmp(section, "round.", 6))
        return 0;
    const char* id = section + 6;
    int number;
    if (!read_integer(id, 1, INT_MAX, &number))
        return 0;

    struct RoundEntry* entry = get_round(reader, number);
    if (!entry)
        return 0;
    struct AnimalTalkRound* round = &entry->round;

    if (!strcmp(name, "note"))
        return read_note(reader->rounds, round, value);
    if (!strcmp(name, "start_ms"))
        return entry->start_ms < 0 && read_integer(value, 0, INT_MAX, &entry->start_ms);
    if (!strcmp(name, "end_ms"))
        return entry->end_ms < 0 && read_integer(value, 0, INT_MAX, &entry->end_ms);
    if (!strcmp(name, "reward_start_ms"))
        return entry->reward_start_ms < 0 && read_integer(value, 0, INT_MAX, &entry->reward_start_ms);
    if (!strcmp(name, "reward_end_ms"))
        return entry->reward_end_ms < 0 && read_integer(value, 0, INT_MAX, &entry->reward_end_ms);
    if (!strcmp(name, "tolerance_ms"))
        return entry->tolerance_ms < 0 && read_integer(value, 0, INT_MAX, &entry->tolerance_ms);
    if (!strcmp(name, "difficulty"))
        return !round->difficulty &&
               read_integer(value, ANIMAL_TALK_MIN_DIFFICULTY, ANIMAL_TALK_MAX_DIFFICULTY, &round->difficulty);
    if (!strcmp(name, "backing"))
        return read_wav_path(round->backing, sizeof(round->backing), value);
    if (!strcmp(name, "vocal"))
        return read_wav_path(round->vocal, sizeof(round->vocal), value);
    if (!strcmp(name, "reward_backing_gain_percent"))
        return round->reward_backing_gain_percent < 0 &&
               read_integer(value, 0, SOUND_PLAYER_MAX_CUE_GAIN_PERCENT, &round->reward_backing_gain_percent);
    if (!strcmp(name, "reward_vocal_gain_percent"))
        return round->reward_vocal_gain_percent < 0 &&
               read_integer(value, 0, SOUND_PLAYER_MAX_CUE_GAIN_PERCENT, &round->reward_vocal_gain_percent);
    if (!strcmp(name, "beats_per_bar"))
        return !round->beats_per_bar && read_integer(value, 1, ANIMAL_TALK_MAX_BEATS_PER_BAR, &round->beats_per_bar);
    if (!strcmp(name, "ticks_per_beat"))
        return !round->ticks_per_beat && read_integer(value, 1, ANIMAL_TALK_MAX_TICKS_PER_BEAT, &round->ticks_per_beat);
    if (!strcmp(name, "bpm"))
    {
        char* end;
        double bpm = strtod(value, &end);
        if (round->beat_frames || end == value || *skip_field_space(end) || !(bpm > 0))
            return 0;
        double frames = (60.0 * SOUND_PLAYER_SAMPLE_RATE) / bpm;
        if (!(frames >= 1 && frames <= UINT_MAX))
            return 0;
        round->beat_frames = (uint64_t)llround(frames);
        return 1;
    }
    return 0;
}

static int validate_round(struct RoundEntry* entry)
{
    struct AnimalTalkRound* round = &entry->round;
    if (!round->backing[0] || !round->vocal[0] || !round->beat_frames || !round->note_count ||
        entry->start_ms < 0 || entry->end_ms <= entry->start_ms || entry->tolerance_ms < 0)
    {
        fprintf(stderr, "Animal Talk config: round.%d requires backing and vocal WAVs, valid start/end, tolerance, BPM and notes\n",
                round->number);
        return 0;
    }

    int reward_start_ms = entry->reward_start_ms < 0 ? entry->start_ms : entry->reward_start_ms;
    int reward_end_ms = entry->reward_end_ms < 0 ? entry->end_ms : entry->reward_end_ms;
    if (reward_start_ms >= reward_end_ms)
    {
        fprintf(stderr, "Animal Talk config: round.%d requires reward_start_ms (%d) before reward_end_ms (%d)\n",
                round->number, reward_start_ms, reward_end_ms);
        return 0;
    }

    if (!round->beats_per_bar)
    {
        fprintf(stderr, "Animal Talk config: round.%d requires beats_per_bar\n", round->number);
        return 0;
    }
    if (!round->ticks_per_beat)
        round->ticks_per_beat = 1;
    if (round->beat_frames < (uint64_t)round->ticks_per_beat)
    {
        fprintf(stderr, "Animal Talk config: round.%d needs at least one audio frame per metronome tick\n", round->number);
        return 0;
    }

    if (!round->difficulty)
        round->difficulty = ANIMAL_TALK_MIN_DIFFICULTY;
    if (round->reward_backing_gain_percent < 0)
        round->reward_backing_gain_percent = 100;
    if (round->reward_vocal_gain_percent < 0)
        round->reward_vocal_gain_percent = 100;
    round->start_frame = ms_to_frames(entry->start_ms);
    round->end_frame = ms_to_frames(entry->end_ms);
    round->reward_start_frame = ms_to_frames(reward_start_ms);
    round->reward_end_frame = ms_to_frames(reward_end_ms);
    round->tolerance_frames = ms_to_frames(entry->tolerance_ms);
    uint64_t duration = round->end_frame - round->start_frame;
    uint64_t previous_end = 0;
    for (int i = 0; i < round->note_count; ++i)
    {
        struct AnimalTalkNote* note = &round->notes[i];
        uint64_t end = note->offset_frames + note->duration_frames;
        /* Independent rounding of WAV endpoints can shorten an excerpt by one frame. */
        if (end == duration + 1)
        {
            --note->duration_frames;
            --end;
        }
        if (note->offset_frames < previous_end || end > duration)
        {
            fprintf(stderr, "Animal Talk config: round.%d note %d overlaps, is unsorted or extends beyond the WAV excerpt\n",
                    round->number, i + 1);
            return 0;
        }
        previous_end = end;
    }
    return 1;
}

int AnimalTalk_load_rounds(const char* path, struct AnimalTalkRounds* rounds)
{
    FILE* file = fopen(path, "r");
#ifndef __linux__
    char parent[256];
    if (!file)
    {
        int length = snprintf(parent, sizeof(parent), "../%s", path);
        if (length >= 0 && (size_t)length < sizeof(parent))
        {
            file = fopen(parent, "r");
            if (file)
                path = parent;
        }
    }
#endif
    if (!file)
    {
        fprintf(stderr, "Animal Talk cannot open round config %s\n", path);
        return 0;
    }

    struct RoundReader* reader = calloc(1, sizeof(*reader));
    if (!reader)
    {
        fclose(file);
        return 0;
    }
    memset(rounds, 0, sizeof(*rounds));
    reader->rounds = rounds;
    reader->attack_ms = reader->decay_ms = reader->release_ms = -1;
    reader->sustain_percent = reader->gain_percent = -1;
    int error = ini_parse_file(file, read_config, reader);
    fclose(file);
    if (error)
    {
        fprintf(stderr, "Animal Talk could not parse %s (INI result %d)\n", path, error);
        free(reader);
        return 0;
    }

    if (reader->attack_ms < 0 || reader->decay_ms < 0 || reader->release_ms < 0 ||
        reader->sustain_percent < 0 || reader->gain_percent < 0)
    {
        fprintf(stderr, "Animal Talk config: [instrument] requires attack_ms, decay_ms, release_ms, sustain_percent and gain_percent\n");
        free(reader);
        return 0;
    }
    rounds->envelope = (struct SoundPlayerEnvelope){
        (uint32_t)ms_to_frames(reader->attack_ms), (uint32_t)ms_to_frames(reader->decay_ms),
        (uint32_t)ms_to_frames(reader->release_ms), (unsigned int)reader->sustain_percent,
        (unsigned int)reader->gain_percent
    };

    for (int i = 0; i < rounds->pitch_count; ++i)
    {
        struct AnimalTalkPitch* pitch = &rounds->pitches[i];
        if (!pitch->wav[0])
        {
            fprintf(stderr, "Animal Talk config: define a WAV for %s in [notes]\n", pitch->name);
            free(reader);
            return 0;
        }
        if (!resolve_wav_path(path, pitch->wav, sizeof(pitch->wav)))
        {
            fprintf(stderr, "Animal Talk config: WAV path too long for %s in [notes]\n", pitch->name);
            free(reader);
            return 0;
        }
    }

    for (int i = 0; i < reader->count; ++i)
    {
        struct RoundEntry* entry = &reader->entries[i];
        if (!validate_round(entry))
        {
            free(reader);
            return 0;
        }
        if (!resolve_wav_path(path, entry->round.backing, sizeof(entry->round.backing)))
        {
            fprintf(stderr, "Animal Talk config: backing WAV path too long for round.%d\n", entry->round.number);
            free(reader);
            return 0;
        }
        if (!resolve_wav_path(path, entry->round.vocal, sizeof(entry->round.vocal)))
        {
            fprintf(stderr, "Animal Talk config: vocal WAV path too long for round.%d\n", entry->round.number);
            free(reader);
            return 0;
        }
        rounds->entries[i] = entry->round;
    }
    rounds->count = reader->count;
    if (!rounds->count)
        fprintf(stderr, "Animal Talk config: no round definitions\n");
    free(reader);
    return rounds->count > 0;
}
