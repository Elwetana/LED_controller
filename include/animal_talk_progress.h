#ifndef LED_CONTROLLER_ANIMAL_TALK_PROGRESS_H
#define LED_CONTROLLER_ANIMAL_TALK_PROGRESS_H

#include <time.h>

#include "animal_talk_vocabulary.h"

enum { ANIMAL_TALK_PROGRESS_SECONDS = 60 * 60 };

time_t AnimalTalk_read_progress(const char* path, const char* vocabulary_path,
                                struct AnimalTalkVocabulary* vocabulary, time_t now);
/* A zero expiration writes an empty save. */
int AnimalTalk_write_progress(const char* path, const char* vocabulary_path,
                              const struct AnimalTalkVocabulary* vocabulary, time_t expires);

#endif
