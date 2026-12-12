#ifndef LED_CONTROLLER_ANIMAL_TALK_PROGRESS_H
#define LED_CONTROLLER_ANIMAL_TALK_PROGRESS_H

#include <time.h>

#include "animal_talk_rounds.h"
#include "animal_talk_vocabulary.h"

enum { ANIMAL_TALK_PROGRESS_SECONDS = 60 * 60 };

struct AnimalTalkProgress
{
    time_t expires;
    int intro_played;
    int completed_rounds[ANIMAL_TALK_MAX_ROUNDS]; // Config round numbers, padded with zeroes.
};

int AnimalTalk_round_completed(const struct AnimalTalkProgress* progress, int round_number);
/* Returns whether this is a newly completed round. */
int AnimalTalk_complete_round(struct AnimalTalkProgress* progress, int round_number);
struct AnimalTalkProgress AnimalTalk_read_progress(const char* path, const char* vocabulary_path,
                                                   struct AnimalTalkVocabulary* vocabulary,
                                                   const struct AnimalTalkRounds* rounds, time_t now);
/* A zero expiration writes an empty save. */
int AnimalTalk_write_progress(const char* path, const char* vocabulary_path,
                              const struct AnimalTalkVocabulary* vocabulary, struct AnimalTalkProgress progress);

#endif
