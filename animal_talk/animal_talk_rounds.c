#define _CRT_SECURE_NO_WARNINGS

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "animal_talk_rounds.h"
#include "ini.h"
#include "sound_player.h"

enum RoundFields
{
    HAS_BACKING = 1, HAS_START = 2, HAS_END = 4, HAS_TOLERANCE = 8, HAS_BPM = 16, HAS_PLAYERS = 32,
    REQUIRED_FIELDS = HAS_BACKING | HAS_START | HAS_END | HAS_TOLERANCE | HAS_BPM,
    MAX_ROUNDS = 32
};

struct RoundEntry
{
    struct AnimalTalkRound round;
    unsigned int fields;
};

struct RoundReader
{
    int active;
    int count;
    struct RoundEntry entries[MAX_ROUNDS];
};

static const char* skip_space(const char* text)
{
    while (isspace((unsigned char)*text))
        ++text;
    return text;
}

static int read_integer(const char** text, int* value)
{
    const char* start = *text;
    char* end;
    errno = 0;
    long parsed = strtol(start, &end, 10);
    if (start == end || errno || parsed < 0 || parsed > INT_MAX)
        return 0;
    *text = skip_space(end);
    *value = (int)parsed;
    return 1;
}

static uint64_t ms_to_frames(uint64_t ms)
{
    return (ms * SOUND_PLAYER_SAMPLE_RATE + 500) / 1000;
}

static int read_note(struct AnimalTalkRound* round, const char* value)
{
    value = skip_space(value);
    const char* comma = strchr(value, ',');
    if (!comma || round->note_count >= ANIMAL_TALK_MAX_NOTES)
        return 0;

    const char* end_pitch = comma;
    while (end_pitch > value && isspace((unsigned char)end_pitch[-1]))
        --end_pitch;
    size_t length = end_pitch - value;
    int player = -1;
    if (length == 2 && value[0] == 'P' && value[1] >= '1' && value[1] < '1' + ANIMAL_TALK_MAX_PLAYERS)
        player = value[1] - '1';
    else if (length == 2 && !strncmp(value, "C5", length))
        player = 0;
    else if (length == 2 && !strncmp(value, "G5", length))
        player = 1;

    const char* times = comma + 1;
    int offset_ms, duration_ms;
    if (player < 0 || !read_integer(&times, &offset_ms) || *times++ != ',' ||
        !read_integer(&times, &duration_ms) || *times || !duration_ms)
        return 0;

    struct AnimalTalkNote* note = &round->notes[round->note_count++];
    note->player = player;
    note->offset_frames = ms_to_frames(offset_ms);
    note->duration_frames = ms_to_frames((uint64_t)offset_ms + duration_ms) - note->offset_frames;
    return 1;
}

static struct RoundEntry* get_round(struct RoundReader* reader, int number)
{
    for (int i = 0; i < reader->count; ++i)
        if (reader->entries[i].round.number == number)
            return &reader->entries[i];

    if (reader->count >= MAX_ROUNDS)
        return NULL;
    struct RoundEntry* entry = &reader->entries[reader->count++];
    entry->round.number = number;
    entry->round.player_count = 2;
    return entry;
}

static int read_config(void* user, const char* section, const char* name, const char* value)
{
    struct RoundReader* reader = user;
    if (!strcmp(section, "animal_talk"))
    {
        int selected;
        if (strcmp(name, "round") || reader->active ||
            !read_integer(&value, &selected) || *value || !selected)
            return 0;
        reader->active = selected;
        return 1;
    }

    if (strncmp(section, "round.", 6))
        return 0;
    const char* id = section + 6;
    int number;
    if (!read_integer(&id, &number) || *id || !number)
        return 0;

    struct RoundEntry* entry = get_round(reader, number);
    if (!entry)
        return 0;
    struct AnimalTalkRound* round = &entry->round;

    if (!strcmp(name, "note"))
        return read_note(round, value);
    if (!strcmp(name, "players"))
    {
        int count;
        if ((entry->fields & HAS_PLAYERS) || !read_integer(&value, &count) || *value ||
            count < 2 || count > ANIMAL_TALK_MAX_PLAYERS)
            return 0;
        entry->fields |= HAS_PLAYERS;
        round->player_count = count;
        return 1;
    }
    if (!strcmp(name, "backing"))
    {
        size_t length = strlen(value);
        if ((entry->fields & HAS_BACKING) || !length || length >= sizeof(round->backing))
            return 0;
        memcpy(round->backing, value, length + 1);
        entry->fields |= HAS_BACKING;
        return 1;
    }
    if (!strcmp(name, "bpm"))
    {
        char* end;
        double bpm = strtod(value, &end);
        if ((entry->fields & HAS_BPM) || end == value || *skip_space(end) || !(bpm > 0))
            return 0;
        double frames = (60.0 * SOUND_PLAYER_SAMPLE_RATE) / bpm;
        if (!(frames >= 1 && frames <= UINT_MAX))
            return 0;
        round->beat_frames = (uint64_t)llround(frames);
        entry->fields |= HAS_BPM;
        return 1;
    }

    unsigned int field;
    uint64_t* destination;
    if (!strcmp(name, "start_ms"))
    {
        field = HAS_START;
        destination = &round->start_frame;
    }
    else if (!strcmp(name, "end_ms"))
    {
        field = HAS_END;
        destination = &round->end_frame;
    }
    else if (!strcmp(name, "tolerance_ms"))
    {
        field = HAS_TOLERANCE;
        destination = &round->tolerance_frames;
    }
    else
        return 0;

    int ms;
    if ((entry->fields & field) || !read_integer(&value, &ms) || *value)
        return 0;
    *destination = ms_to_frames(ms);
    entry->fields |= field;
    return 1;
}

static int validate_round(struct RoundEntry* entry)
{
    struct AnimalTalkRound* round = &entry->round;
    if ((entry->fields & REQUIRED_FIELDS) != REQUIRED_FIELDS || !round->note_count || round->start_frame >= round->end_frame)
    {
        fprintf(stderr, "Animal Talk config: round.%d requires a backing, valid start/end, tolerance, BPM and notes\n",
                round->number);
        return 0;
    }

    uint64_t duration = round->end_frame - round->start_frame;
    uint64_t previous_end = 0;
    unsigned int roles = 0;
    for (int i = 0; i < round->note_count; ++i)
    {
        struct AnimalTalkNote* note = &round->notes[i];
        if (note->player >= round->player_count)
        {
            fprintf(stderr, "Animal Talk config: round.%d note %d has a role outside its player count\n",
                    round->number, i + 1);
            return 0;
        }
        roles |= 1u << note->player;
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
    if (roles != (1u << round->player_count) - 1)
    {
        fprintf(stderr, "Animal Talk config: round.%d needs a note for every player\n", round->number);
        return 0;
    }
    return 1;
}

int AnimalTalk_load_rounds(const char* path, struct AnimalTalkRound* rounds)
{
    FILE* file = fopen(path, "r");
#ifndef __linux__
    if (!file)
    {
        char parent[256];
        int length = snprintf(parent, sizeof(parent), "../%s", path);
        if (length >= 0 && (size_t)length < sizeof(parent))
            file = fopen(parent, "r");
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
    int error = ini_parse_file(file, read_config, reader);
    fclose(file);
    if (error)
    {
        fprintf(stderr, "Animal Talk could not parse %s (INI result %d)\n", path, error);
        free(reader);
        return 0;
    }

    int found = 0;
    for (int i = 0; i < reader->count; ++i)
    {
        struct RoundEntry* entry = &reader->entries[i];
        if (!validate_round(entry))
        {
            free(reader);
            return 0;
        }
        int count = entry->round.player_count;
        if (!rounds[count].number || entry->round.number == reader->active)
            rounds[count] = entry->round;
        if (entry->round.number == reader->active || !reader->active)
            found = 1;
    }
    if (!found)
        fprintf(stderr, "Animal Talk config: no playable definition for round %d\n", reader->active);
    free(reader);
    return found;
}
