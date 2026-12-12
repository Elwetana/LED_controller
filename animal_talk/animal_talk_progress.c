#define _CRT_SECURE_NO_WARNINGS

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "animal_talk_progress.h"

static const char round_prefix[] = ".round:";

int AnimalTalk_round_completed(const struct AnimalTalkProgress* progress, int round_number)
{
    for (int i = 0; i < ANIMAL_TALK_MAX_ROUNDS && progress->completed_rounds[i]; ++i)
        if (progress->completed_rounds[i] == round_number)
            return 1;
    return 0;
}

int AnimalTalk_complete_round(struct AnimalTalkProgress* progress, int round_number)
{
    if (round_number <= 0)
        return 0;
    for (int i = 0; i < ANIMAL_TALK_MAX_ROUNDS; ++i)
    {
        if (progress->completed_rounds[i] == round_number)
            return 0;
        if (!progress->completed_rounds[i])
        {
            progress->completed_rounds[i] = round_number;
            return 1;
        }
    }
    return 0;
}

static int configured_round_number(const char* text, const struct AnimalTalkRounds* rounds)
{
    if (!*text || strspn(text, "0123456789") != strlen(text))
        return 0;
    errno = 0;
    long number = strtol(text, NULL, 10);
    if (errno || number <= 0 || number > INT_MAX)
        return 0;
    for (int i = 0; i < rounds->count; ++i)
        if (rounds->entries[i].number == number)
            return (int)number;
    return 0;
}

static int read_progress_item(FILE* file, char* item)
{
    while (fscanf(file, "%23s", item) == 1)
    {
        int next = fgetc(file);
        if (next == EOF || isspace(next))
            return 1;
        // Discard the rest of an oversized item before looking for the next one.
        do
        {
            next = fgetc(file);
        } while (next != EOF && !isspace(next));
    }
    return 0;
}

struct AnimalTalkProgress AnimalTalk_read_progress(const char* path, const char* vocabulary_path,
                                                   struct AnimalTalkVocabulary* vocabulary,
                                                   const struct AnimalTalkRounds* rounds, time_t now)
{
    for (int i = 0; i < vocabulary->word_count; ++i)
        vocabulary->words[i].learned = 0;

    struct AnimalTalkProgress progress = {0};
    FILE* file = fopen(path, "r");
    if (!file)
        return progress;

    char identity[512];
    char word[sizeof(vocabulary->words[0].name)];
    long long expires;
    if (fgets(identity, sizeof(identity), file) &&
        identity[strcspn(identity, "\r\n")] == '\n')
    {
        identity[strcspn(identity, "\r\n")] = '\0';
        if (!strcmp(identity, vocabulary_path) && fscanf(file, "%lld", &expires) == 1 &&
            expires > (long long)now && expires - (long long)now <= ANIMAL_TALK_PROGRESS_SECONDS)
        {
            progress.expires = (time_t)expires;
            while (read_progress_item(file, word))
            {
                if (!strcmp(word, ".intro"))
                {
                    progress.intro_played = 1;
                    continue;
                }
                if (!strncmp(word, round_prefix, sizeof(round_prefix) - 1))
                {
                    int round_number = configured_round_number(word + sizeof(round_prefix) - 1, rounds);
                    AnimalTalk_complete_round(&progress, round_number);
                    continue;
                }

                int index = AnimalTalk_find_word(vocabulary, word);
                if (index >= 0 && vocabulary->words[index].teachable)
                    vocabulary->words[index].learned = 1;
            }
        }
    }
    fclose(file);
    return progress;
}

int AnimalTalk_write_progress(const char* path, const char* vocabulary_path,
                              const struct AnimalTalkVocabulary* vocabulary, struct AnimalTalkProgress progress)
{
    char temporary[512];
    int length = snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    if (length < 0 || (size_t)length >= sizeof(temporary))
        return 0;
    FILE* file = fopen(temporary, "w");
    if (!file)
        return 0;

    int ok = fprintf(file, "%s\n%lld\n", vocabulary_path, (long long)progress.expires) >= 0;
    if (ok && progress.expires && progress.intro_played)
        ok = fputs(".intro\n", file) >= 0;
    for (int i = 0; progress.expires && i < vocabulary->word_count && ok; ++i)
        if (vocabulary->words[i].learned)
            ok = fprintf(file, "%s\n", vocabulary->words[i].name) >= 0;
    for (int i = 0; progress.expires && i < ANIMAL_TALK_MAX_ROUNDS && progress.completed_rounds[i] && ok; ++i)
        ok = fprintf(file, "%s%d\n", round_prefix, progress.completed_rounds[i]) >= 0;
    if (fclose(file))
        ok = 0;
    if (ok)
    {
#ifdef _WIN32
        ok = MoveFileExA(temporary, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
        ok = rename(temporary, path) == 0;
#endif
    }
    if (!ok)
        remove(temporary);
    return ok;
}
