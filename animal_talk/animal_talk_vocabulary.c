#define _CRT_SECURE_NO_WARNINGS

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "animal_talk_fields.h"
#include "animal_talk_vocabulary.h"
#include "ini.h"


struct ColourPairNames
{
    char first[ANIMAL_TALK_COLOUR_NAME_SIZE];
    char second[ANIMAL_TALK_COLOUR_NAME_SIZE];
};

struct EntishColour
{
    char name[ANIMAL_TALK_COLOUR_NAME_SIZE];
    int syllable;
};

struct VocabularyReader
{
    struct AnimalTalkVocabulary* vocabulary;
    struct ColourPairNames word_colours[ANIMAL_TALK_MAX_WORDS];
    struct ColourPairNames group_colours[2];
    char entish_directory[160];
    int entish_colour_count;
    struct EntishColour entish_colours[ANIMAL_TALK_MAX_COLOURS];
    char expressions[ANIMAL_TALK_MAX_CLUES][ANIMAL_TALK_MAX_SIGNS * 24];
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

static int read_colour_pair(const char** value, struct ColourPairNames* pair)
{
    return read_comma_field(value, pair->first, sizeof(pair->first)) &&
           read_comma_field(value, pair->second, sizeof(pair->second));
}

static int valid_name(const char* name)
{
    return *name && name[strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")] == '\0';
}

static int find_colour(const struct AnimalTalkPalette* palette, const char* name)
{
    for (int i = 0; i < palette->count; ++i)
        if (!strcmp(palette->colours[i].name, name))
            return i;
    return -1;
}

int AnimalTalk_find_word(const struct AnimalTalkVocabulary* vocabulary, const char* name)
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


static int contains_control_characters(const char* text)
{
    for (size_t i = 0; text[i]; ++i)
    {
        if (iscntrl((unsigned char)text[i]))
            return 1;
    }
    return 0;
}

static int read_colour(struct AnimalTalkPalette* palette, const char* name, const char* value)
{
    int rgb;
    if (palette->count == ANIMAL_TALK_MAX_COLOURS)
    {
        fprintf(stderr, "Animal Talk config: a palette can contain up to %d colours\n", ANIMAL_TALK_MAX_COLOURS);
        return 0;
    }
    if (!*name || strlen(name) >= sizeof(palette->colours[0].name) || contains_control_characters(name) ||
        find_colour(palette, name) >= 0 || !read_rgb(value, &rgb))
        return 0;

    for (int i = 0; i < palette->count; ++i)
        if (palette->colours[i].rgb == (uint32_t)rgb)
            return 0;
    struct AnimalTalkColour* colour = &palette->colours[palette->count++];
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
    if (!read_comma_field(&value, word->name, sizeof(word->name)) || !valid_name(word->name) ||
        AnimalTalk_find_word(vocabulary, word->name) >= 0 ||
        !read_comma_field(&value, word->wav, sizeof(word->wav)) ||
        !read_colour_pair(&value, &reader->word_colours[index]))
        return 0;
    if (value)
    {
        if (!read_comma_field(&value, word->gloss, sizeof(word->gloss)) || value ||
            contains_control_characters(word->gloss) || strpbrk(word->gloss, "\"\\"))
            return 0;
    }
    else
        strcpy(word->gloss, word->name);
    ++vocabulary->word_count;
    return 1;
}

static int read_text_once(char* target, size_t size, const char* value)
{
    size_t length = strlen(value);
    if (*target || !length || length >= size || contains_control_characters(value))
        return 0;
    memcpy(target, value, length + 1);
    return 1;
}

int AnimalTalk_find_clue(const struct AnimalTalkVocabulary* vocabulary, const char* id)
{
    for (int i = 0; i < vocabulary->clue_count; ++i)
        if (!strcmp(vocabulary->clues[i].id, id))
            return i;
    return -1;
}

static int read_named_clue(struct VocabularyReader* reader, const char* id, const char* name, const char* value)
{
    struct AnimalTalkVocabulary* vocabulary = reader->vocabulary;
    size_t length = strlen(id);
    if (strcmp(name, "words") || !*value || !length || length >= sizeof(vocabulary->clues[0].id) ||
        strspn(id, "abcdefghijklmnopqrstuvwxyz0123456789_-") != length)
        return 0;

    int index = AnimalTalk_find_clue(vocabulary, id);
    if (index < 0)
    {
        if (vocabulary->clue_count == ANIMAL_TALK_MAX_CLUES)
            return 0;
        index = vocabulary->clue_count++;
        strcpy(vocabulary->clues[index].id, id);
    }

    char* expression = reader->expressions[index];
    size_t used = strlen(expression);
    int written = snprintf(expression + used, sizeof(reader->expressions[index]) - used,
                           "%s%s", used ? " " : "", value);
    return written >= 0 && (size_t)written < sizeof(reader->expressions[index]) - used;
}

static int read_group(struct VocabularyReader* reader, const char* name, const char* value)
{
    int index;
    if (!strcmp(name, "open"))
        index = 0;
    else if (!strcmp(name, "close"))
        index = 1;
    else
        return 0;

    struct ColourPairNames* pair = &reader->group_colours[index];
    return !pair->first[0] && read_colour_pair(&value, pair) && !value;
}

static int read_reveal(struct AnimalTalkReveal* reveal, const char* name, const char* value)
{
    if (!strcmp(name, "wav"))
        return read_text_once(reveal->wav, sizeof(reveal->wav), value);
    if (!strcmp(name, "announcement_wait_ms"))
        return reveal->announcement_wait_ms < 0 && parse_number(value, 10, 0, 60000, &reveal->announcement_wait_ms);
    if (!strcmp(name, "sign_wait_ms"))
        return reveal->sign_wait_ms < 0 && parse_number(value, 10, 0, 60000, &reveal->sign_wait_ms);
    if (!strcmp(name, "wave_ms"))
        return reveal->wave_ms < 0 && parse_number(value, 10, 0, 60000, &reveal->wave_ms);
    if (!strcmp(name, "fade_ms"))
        return reveal->fade_ms < 0 && parse_number(value, 10, 0, 60000, &reveal->fade_ms);
    return 0;
}

static int read_entish(struct VocabularyReader* reader, const char* name, const char* value)
{
    if (!strcmp(name, "directory"))
        return read_text_once(reader->entish_directory, sizeof(reader->entish_directory), value);

    int syllable;
    if (!valid_name(name) || strlen(name) >= ANIMAL_TALK_COLOUR_NAME_SIZE ||
        reader->entish_colour_count == ANIMAL_TALK_MAX_COLOURS || !parse_number(value, 10, 1, 6, &syllable))
        return 0;
    struct EntishColour* colour = &reader->entish_colours[reader->entish_colour_count++];
    strcpy(colour->name, name);
    colour->syllable = syllable;
    return 1;
}

static int read_config(void* user, const char* section, const char* name, const char* value)
{
    struct VocabularyReader* reader = user;
    struct AnimalTalkVocabulary* vocabulary = reader->vocabulary;
    if (!strcmp(section, "colours"))
        return valid_name(name) && read_colour(&vocabulary->language, name, value);
    if (!strcmp(section, "rhythm_colours"))
        return read_colour(&vocabulary->rhythm, name, value);
    if (!strcmp(section, "vocabulary"))
        return !strcmp(name, "word") && read_word(reader, value);
    if (!strcmp(section, "intro"))
        return !strcmp(name, "wav") && read_text_once(vocabulary->intro_wav, sizeof(vocabulary->intro_wav), value);
    if (!strcmp(section, "reveal"))
        return read_reveal(&vocabulary->reveal, name, value);
    if (!strcmp(section, "entish"))
        return read_entish(reader, name, value);
    if (!strcmp(section, "clues"))
        return !strcmp(name, "join_prompt") &&
               read_text_once(vocabulary->join_prompt, sizeof(vocabulary->join_prompt), value);
    if (!strncmp(section, "clue.", 5))
        return read_named_clue(reader, section + 5, name, value);
    if (!strcmp(section, "grammar"))
        return read_group(reader, name, value);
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
    if (!strcmp(name, "note_gap_ms"))
        return vocabulary->note_gap_ms < 0 && parse_number(value, 10, 0, 60000, &vocabulary->note_gap_ms);
    return 0;
}

static int resolve_pair(const struct AnimalTalkVocabulary* vocabulary, const struct ColourPairNames* names,
                        int colours[2])
{
    int first = find_colour(&vocabulary->language, names->first);
    int second = find_colour(&vocabulary->language, names->second);
    if (first < 0 || second < 0)
        return 0;
    colours[0] = first < second ? first : second;
    colours[1] = first < second ? second : first;
    return 1;
}

static int same_pair(const int first[2], const int second[2])
{
    return first[0] == second[0] && first[1] == second[1];
}

static int append_sign(struct AnimalTalkClue* clue, int sign, int part_start)
{
    if (clue->sign_count == ANIMAL_TALK_MAX_SIGNS)
        return 0;
    clue->signs[clue->sign_count++] = (struct AnimalTalkClueSign){sign, part_start};
    return 1;
}

/* A sequence contains words and groups. Leave a group's closing parenthesis for its caller. */
static int read_clue_sequence(struct AnimalTalkVocabulary* vocabulary, struct AnimalTalkClue* clue,
                              const char** cursor, int inside_group)
{
    const char* text = skip_field_space(*cursor);
    int has_content = 0;
    int follows_group = 0;
    while (*text && *text != ')')
    {
        if (*text == '(')
        {
            if (!vocabulary->has_groups || !append_sign(clue, ANIMAL_TALK_OPEN_GROUP, !inside_group))
                return 0;
            ++text;
            if (!read_clue_sequence(vocabulary, clue, &text, 1) || *text != ')' ||
                !append_sign(clue, ANIMAL_TALK_CLOSE_GROUP, 0))
                return 0;
            ++text;
            follows_group = 1;
        }
        else
        {
            char name[sizeof(vocabulary->words[0].name)];
            size_t length = strcspn(text, "()" ANIMAL_TALK_FIELD_SPACE);
            if (length >= sizeof(name))
                return 0;
            memcpy(name, text, length);
            name[length] = '\0';
            int word = AnimalTalk_find_word(vocabulary, name);
            if (word < 0 || !append_sign(clue, word, !inside_group && follows_group))
                return 0;
            vocabulary->words[word].teachable = 1;
            text += length;
            follows_group = 0;
        }
        has_content = 1;
        text = skip_field_space(text);
    }

    *cursor = text;
    return has_content;
}

static int resolve_clues(struct VocabularyReader* reader)
{
    struct AnimalTalkVocabulary* vocabulary = reader->vocabulary;
    if (reader->group_colours[0].first[0] || reader->group_colours[1].first[0])
    {
        if (!resolve_pair(vocabulary, &reader->group_colours[0], vocabulary->group_colours[0]) ||
            !resolve_pair(vocabulary, &reader->group_colours[1], vocabulary->group_colours[1]) ||
            same_pair(vocabulary->group_colours[0], vocabulary->group_colours[1]))
            return 0;
        for (int i = 0; i < vocabulary->word_count; ++i)
            if (same_pair(vocabulary->words[i].colours, vocabulary->group_colours[0]) ||
                same_pair(vocabulary->words[i].colours, vocabulary->group_colours[1]))
                return 0;
        vocabulary->has_groups = 1;
    }

    if (!vocabulary->clue_count || !vocabulary->join_prompt[0])
    {
        fprintf(stderr, "Animal Talk config: define a join prompt and at least one personal clue\n");
        return 0;
    }
    for (int i = 0; i < vocabulary->clue_count; ++i)
    {
        const char* text = reader->expressions[i];
        if (!read_clue_sequence(vocabulary, &vocabulary->clues[i], &text, 0) || *text)
        {
            fprintf(stderr, "Animal Talk invalid words or grouping in personal clue %d\n", i + 1);
            return 0;
        }
    }
    return 1;
}

static int resolve_entish(struct VocabularyReader* reader, const char* path)
{
    char* directory = reader->entish_directory;
    if (!directory[0])
    {
        if (reader->entish_colour_count)
            fprintf(stderr, "Animal Talk config: [entish] requires directory\n");
        return reader->entish_colour_count == 0;
    }
    if (!resolve_wav_path(path, directory, sizeof(reader->entish_directory)))
    {
        fprintf(stderr, "Animal Talk Entish directory path too long\n");
        return 0;
    }

    struct AnimalTalkVocabulary* vocabulary = reader->vocabulary;
    int syllables[ANIMAL_TALK_MAX_COLOURS] = {0};
    for (int i = 0; i < reader->entish_colour_count; ++i)
    {
        const struct EntishColour* mapping = &reader->entish_colours[i];
        int colour = find_colour(&vocabulary->language, mapping->name);
        if (colour < 0 || syllables[colour])
        {
            fprintf(stderr, "Animal Talk config: unknown or repeated Entish colour %s\n", mapping->name);
            return 0;
        }
        syllables[colour] = mapping->syllable;
    }
    for (int i = 0; i < vocabulary->word_count; ++i)
    {
        struct AnimalTalkWord* word = &vocabulary->words[i];
        int first = syllables[word->colours[0]];
        int second = syllables[word->colours[1]];
        if (!first || !second)
        {
            fprintf(stderr, "Animal Talk config: [entish] needs a syllable for both colours of %s\n", word->name);
            return 0;
        }
        int lower = first < second ? first : second;
        int higher = first < second ? second : first;
        int length = snprintf(word->entish_wav, sizeof(word->entish_wav), "%s/whale_%d_%d.wav", directory, lower, higher);
        if (length < 0 || (size_t)length >= sizeof(word->entish_wav))
        {
            fprintf(stderr, "Animal Talk Entish WAV path too long for %s\n", word->name);
            return 0;
        }
    }
    return 1;
}

static int resolve_config(struct VocabularyReader* reader, const char* path)
{
    struct AnimalTalkVocabulary* vocabulary = reader->vocabulary;
    if (vocabulary->note_gap_ms < 0)
    {
        fprintf(stderr, "Animal Talk config: [display] requires note_gap_ms\n");
        return 0;
    }
    if (!vocabulary->word_count || vocabulary->block_length < 0 || vocabulary->sign_ms < 0 ||
        vocabulary->word_gap_ms < 0 || vocabulary->part_gap_ms < 0)
        return 0;

    if (!vocabulary->rhythm.count)
    {
        fprintf(stderr, "Animal Talk config: define the palette in [rhythm_colours]\n");
        return 0;
    }

    for (int i = 0; i < vocabulary->word_count; ++i)
    {
        struct AnimalTalkWord* word = &vocabulary->words[i];
        if (!resolve_pair(vocabulary, &reader->word_colours[i], word->colours))
            return 0;
        for (int j = 0; j < i; ++j)
            if (same_pair(vocabulary->words[j].colours, word->colours))
                return 0;
    }

    if (!resolve_clues(reader) || !resolve_entish(reader, path))
        return 0;
    for (int i = 0; i < vocabulary->word_count; ++i)
        vocabulary->teachable_count += vocabulary->words[i].teachable;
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
    vocabulary->note_gap_ms = -1;
    struct AnimalTalkReveal* reveal = &vocabulary->reveal;
    reveal->announcement_wait_ms = reveal->sign_wait_ms = reveal->wave_ms = reveal->fade_ms = -1;
    struct VocabularyReader* reader = calloc(1, sizeof(*reader));
    if (!reader)
    {
        fclose(file);
        return 0;
    }
    reader->vocabulary = vocabulary;
    int error = ini_parse_file(file, read_config, reader);
    fclose(file);
    int valid = !error && resolve_config(reader, path);
    free(reader);
    if (!valid)
    {
        fprintf(stderr, "Animal Talk invalid vocabulary config %s (INI result %d)\n", path, error);
        return 0;
    }

    for (int i = 0; i < vocabulary->word_count; ++i)
    {
        if (!resolve_wav_path(path, vocabulary->words[i].wav, sizeof(vocabulary->words[i].wav)))
        {
            fprintf(stderr, "Animal Talk vocabulary WAV path too long for %s\n", vocabulary->words[i].name);
            return 0;
        }
    }
    if (vocabulary->intro_wav[0] &&
        !resolve_wav_path(path, vocabulary->intro_wav, sizeof(vocabulary->intro_wav)))
    {
        fprintf(stderr, "Animal Talk intro WAV path too long\n");
        return 0;
    }
    if (reveal->wav[0] && !resolve_wav_path(path, reveal->wav, sizeof(reveal->wav)))
    {
        fprintf(stderr, "Animal Talk reveal WAV path too long\n");
        return 0;
    }
    if (reveal->announcement_wait_ms < 0)
        reveal->announcement_wait_ms = 3000;
    if (reveal->sign_wait_ms < 0)
        reveal->sign_wait_ms = 1500;
    if (reveal->wave_ms < 0)
        reveal->wave_ms = 4000;
    if (reveal->fade_ms < 0)
        reveal->fade_ms = 1000;
    return 1;
}
