#define _CRT_SECURE_NO_WARNINGS

#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "animal_talk_progress.h"

time_t AnimalTalk_read_progress(const char* path, const char* vocabulary_path,
                                struct AnimalTalkVocabulary* vocabulary, time_t now)
{
    for (int i = 0; i < vocabulary->word_count; ++i)
        vocabulary->words[i].learned = 0;

    FILE* file = fopen(path, "r");
    if (!file)
        return 0;

    time_t expiration = 0;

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
            expiration = (time_t)expires;
            while (fscanf(file, "%23s", word) == 1)
                for (int i = 0; i < vocabulary->word_count; ++i)
                    if (!strcmp(word, vocabulary->words[i].name))
                        vocabulary->words[i].learned = 1;
        }
    }
    fclose(file);
    return expiration;
}

int AnimalTalk_write_progress(const char* path, const char* vocabulary_path,
                              const struct AnimalTalkVocabulary* vocabulary, time_t expires)
{
    char temporary[512];
    int length = snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    if (length < 0 || (size_t)length >= sizeof(temporary))
        return 0;
    FILE* file = fopen(temporary, "w");
    if (!file)
        return 0;

    int ok = fprintf(file, "%s\n%lld\n", vocabulary_path, (long long)expires) >= 0;
    for (int i = 0; expires && i < vocabulary->word_count && ok; ++i)
        if (vocabulary->words[i].learned)
            ok = fprintf(file, "%s\n", vocabulary->words[i].name) >= 0;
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
