#define _CRT_SECURE_NO_WARNINGS

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "animal_talk_vocabulary.h"
#include "ini.h"

const char* const AnimalTalk_rhythm_colour_names[ANIMAL_TALK_RHYTHM_COLOUR_COUNT] =
{
    "BLUE", "RED", "GOLD"
};

static const uint32_t default_rhythm_colours[ANIMAL_TALK_RHYTHM_COLOUR_COUNT] =
{
    0x2674ff, 0xff4526, 0xffba24
};

struct VocabularyReader
{
    struct AnimalTalkVocabulary* vocabulary;
    char word_colours[ANIMAL_TALK_MAX_WORDS][2][24];
    char part_words[ANIMAL_TALK_MAX_PARTS][INI_MAX_LINE];
    int expected_words;
    int current_part;
};

static int parse_number(const char* text, int base, int min, int max, int* value)
{
    char* end;
    long parsed = strtol(text, &end, base);
    if (end == text || *end || parsed < min || parsed > max)
        return 0;
    *value = (int)parsed;
    return 1;
}

static int read_field(const char** value, char* field, size_t size)
{
    const char* start = *value;
    if (!start)
        return 0;
    const char* comma = strchr(start, ',');
    const char* end = comma ? comma : start + strlen(start);
    while (start < end && isspace((unsigned char)*start))
        ++start;
    while (start < end && isspace((unsigned char)end[-1]))
        --end;

    size_t length = end - start;
    if (!length || length >= size)
        return 0;
    memcpy(field, start, length);
    field[length] = '\0';
    *value = comma ? comma + 1 : NULL;
    return 1;
}

static int valid_name(const char* name)
{
    return *name && name[strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")] == '\0';
}

static int find_colour(const struct AnimalTalkVocabulary* vocabulary, const char* name)
{
    for (int i = 0; i < vocabulary->colour_count; ++i)
        if (!strcmp(vocabulary->colours[i].name, name))
            return i;
    return -1;
}

static int find_word(const struct AnimalTalkVocabulary* vocabulary, const char* name)
{
    for (int i = 0; i < vocabulary->word_count; ++i)
        if (!strcmp(vocabulary->words[i].name, name))
            return i;
    return -1;
}

static int read_rgb(const char* value, int* rgb)
{
    return strlen(value) == 8 && !strncmp(value, "0x", 2) &&
           strspn(value + 2, "0123456789abcdefABCDEF") == 6 &&
           parse_number(value + 2, 16, 1, 0xffffff, rgb);
}

static int read_rhythm_colour(struct AnimalTalkVocabulary* vocabulary, const char* name, const char* value)
{
    int rgb;
    if (!read_rgb(value, &rgb))
        return 0;
    for (int i = 0; i < ANIMAL_TALK_RHYTHM_COLOUR_COUNT; ++i)
        if (!strcmp(name, AnimalTalk_rhythm_colour_names[i]) && !vocabulary->rhythm_colours[i])
        {
            vocabulary->rhythm_colours[i] = (uint32_t)rgb;
            return 1;
        }
    return 0;
}

static int read_colour(struct AnimalTalkVocabulary* vocabulary, const char* name, const char* value)
{
    int rgb;
    if (vocabulary->colour_count == ANIMAL_TALK_MAX_COLOURS ||
        !valid_name(name) || strlen(name) >= sizeof(vocabulary->colours[0].name) ||
        find_colour(vocabulary, name) >= 0 || !read_rgb(value, &rgb))
        return 0;

    for (int i = 0; i < vocabulary->colour_count; ++i)
        if (vocabulary->colours[i].rgb == (uint32_t)rgb)
            return 0;
    struct AnimalTalkColour* colour = &vocabulary->colours[vocabulary->colour_count++];
    strcpy(colour->name, name);
    colour->rgb = (uint32_t)rgb;
    return 1;
}

static int read_word(struct VocabularyReader* reader, const char* value)
{
    struct AnimalTalkVocabulary* vocabulary = reader->vocabulary;
    if (vocabulary->word_count == ANIMAL_TALK_MAX_WORDS)
        return 0;

    int index = vocabulary->word_count;
    struct AnimalTalkWord* word = &vocabulary->words[index];
    if (!read_field(&value, word->name, sizeof(word->name)) || !valid_name(word->name) ||
        find_word(vocabulary, word->name) >= 0 ||
        !read_field(&value, word->wav, sizeof(word->wav)) ||
        !read_field(&value, reader->word_colours[index][0], sizeof(reader->word_colours[index][0])) ||
        !read_field(&value, reader->word_colours[index][1], sizeof(reader->word_colours[index][1])))
        return 0;
    if (value)
    {
        if (!read_field(&value, word->gloss, sizeof(word->gloss)) || value)
            return 0;
        for (const unsigned char* c = (const unsigned char*)word->gloss; *c; ++c)
            if (*c < 32 || *c == '"' || *c == '\\')
                return 0;
    }
    else
        strcpy(word->gloss, word->name);
    ++vocabulary->word_count;
    return 1;
}

static int read_part(struct VocabularyReader* reader, const char* name, const char* value)
{
    struct AnimalTalkVocabulary* vocabulary = reader->vocabulary;
    if (!strcmp(name, "order"))
    {
        int order;
        if (!parse_number(value, 10, 0, ANIMAL_TALK_MAX_PARTS - 1, &order) ||
            vocabulary->parts[order].word_count || reader->part_words[order][0] ||
            (reader->current_part >= 0 && (!vocabulary->parts[reader->current_part].word_count ||
                                          !reader->part_words[reader->current_part][0])))
            return 0;
        reader->current_part = order;
        return 1;
    }

    int part = reader->current_part;
    if (part < 0)
        return 0;
    if (!strcmp(name, "n_words"))
        return !vocabulary->parts[part].word_count &&
               parse_number(value, 10, 1, ANIMAL_TALK_MAX_WORDS, &vocabulary->parts[part].word_count);
    if (strcmp(name, "words") || !*value || reader->part_words[part][0] ||
        strlen(value) >= sizeof(reader->part_words[part]))
        return 0;
    strcpy(reader->part_words[part], value);
    return 1;
}

static int read_config(void* user, const char* section, const char* name, const char* value)
{
    struct VocabularyReader* reader = user;
    struct AnimalTalkVocabulary* vocabulary = reader->vocabulary;
    if (!strcmp(section, "colours"))
        return read_colour(vocabulary, name, value);
    if (!strcmp(section, "rhythm_colours"))
        return read_rhythm_colour(vocabulary, name, value);
    if (!strcmp(section, "vocabulary"))
    {
        if (!strcmp(name, "word"))
            return read_word(reader, value);
        return !strcmp(name, "n_words") && !reader->expected_words &&
               parse_number(value, 10, 1, ANIMAL_TALK_MAX_WORDS, &reader->expected_words);
    }
    if (!strcmp(section, "clue"))
        return !strcmp(name, "n_parts") && !vocabulary->part_count &&
               parse_number(value, 10, 1, ANIMAL_TALK_MAX_PARTS, &vocabulary->part_count);
    if (!strcmp(section, "part"))
        return read_part(reader, name, value);
    if (strcmp(section, "display"))
        return 0;

    if (!strcmp(name, "block_length"))
        return vocabulary->block_length < 0 && parse_number(value, 10, 1, 1000000, &vocabulary->block_length);
    if (!strcmp(name, "sign_ms"))
        return vocabulary->sign_ms < 0 && parse_number(value, 10, 1, 60000, &vocabulary->sign_ms);
    if (!strcmp(name, "word_gap_ms"))
        return vocabulary->word_gap_ms < 0 && parse_number(value, 10, 0, 60000, &vocabulary->word_gap_ms);
    if (!strcmp(name, "part_gap_ms"))
        return vocabulary->part_gap_ms < 0 && parse_number(value, 10, 0, 60000, &vocabulary->part_gap_ms);
    return 0;
}

static int resolve_config(struct VocabularyReader* reader)
{
    struct AnimalTalkVocabulary* vocabulary = reader->vocabulary;
    if (!vocabulary->word_count || vocabulary->word_count != reader->expected_words ||
        !vocabulary->part_count || vocabulary->block_length < 0 || vocabulary->sign_ms < 0 ||
        vocabulary->word_gap_ms < 0 || vocabulary->part_gap_ms < 0)
        return 0;

    for (int i = 0; i < ANIMAL_TALK_RHYTHM_COLOUR_COUNT; ++i)
    {
        if (!vocabulary->rhythm_colours[i])
            vocabulary->rhythm_colours[i] = default_rhythm_colours[i];
        for (int j = 0; j < i; ++j)
            if (vocabulary->rhythm_colours[i] == vocabulary->rhythm_colours[j])
                return 0;
    }

    for (int i = 0; i < vocabulary->word_count; ++i)
    {
        struct AnimalTalkWord* word = &vocabulary->words[i];
        int first = find_colour(vocabulary, reader->word_colours[i][0]);
        int second = find_colour(vocabulary, reader->word_colours[i][1]);
        if (first < 0 || second < 0)
            return 0;
        word->colours[0] = first < second ? first : second;
        word->colours[1] = first < second ? second : first;
        for (int j = 0; j < i; ++j)
            if (vocabulary->words[j].colours[0] == word->colours[0] &&
                vocabulary->words[j].colours[1] == word->colours[1])
                return 0;
    }

    for (int i = 0; i < ANIMAL_TALK_MAX_PARTS; ++i)
    {
        struct AnimalTalkCluePart* part = &vocabulary->parts[i];
        if (i >= vocabulary->part_count)
        {
            if (part->word_count || reader->part_words[i][0])
                return 0;
            continue;
        }
        if (!part->word_count)
            return 0;
        const char* words = reader->part_words[i];
        for (int j = 0; j < part->word_count; ++j)
        {
            char name[24];
            if (!read_field(&words, name, sizeof(name)))
                return 0;
            part->words[j] = find_word(vocabulary, name);
            if (part->words[j] < 0)
                return 0;
        }
        if (words)
            return 0;
    }
    return 1;
}

int AnimalTalk_load_vocabulary(const char* path, struct AnimalTalkVocabulary* vocabulary)
{
    FILE* file = fopen(path, "r");
#ifndef __linux__
    char parent[512];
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
        fprintf(stderr, "Animal Talk cannot open vocabulary config %s\n", path);
        return 0;
    }

    memset(vocabulary, 0, sizeof(*vocabulary));
    vocabulary->block_length = vocabulary->sign_ms = vocabulary->word_gap_ms = vocabulary->part_gap_ms = -1;
    struct VocabularyReader reader = {.vocabulary = vocabulary, .current_part = -1};
    int error = ini_parse_file(file, read_config, &reader);
    fclose(file);
    if (error || !resolve_config(&reader))
    {
        fprintf(stderr, "Animal Talk invalid vocabulary config %s (INI result %d)\n", path, error);
        return 0;
    }

    const char* separator = strrchr(path, '/');
#ifdef _WIN32
    const char* backslash = strrchr(path, '\\');
    if (backslash && (!separator || backslash > separator))
        separator = backslash;
#endif
    size_t prefix = separator ? (size_t)(separator - path) + 1 : 0;
    for (int i = 0; i < vocabulary->word_count; ++i)
    {
        char* wav = vocabulary->words[i].wav;
        size_t length = strlen(wav);
        if (prefix + length >= sizeof(vocabulary->words[i].wav))
        {
            fprintf(stderr, "Animal Talk vocabulary WAV path too long for %s\n", vocabulary->words[i].name);
            return 0;
        }
        memmove(wav + prefix, wav, length + 1);
        memcpy(wav, path, prefix);
    }
    return 1;
}
