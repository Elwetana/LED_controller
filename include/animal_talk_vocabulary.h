#ifndef LED_CONTROLLER_ANIMAL_TALK_VOCABULARY_H
#define LED_CONTROLLER_ANIMAL_TALK_VOCABULARY_H

#include <stdint.h>

enum
{
    ANIMAL_TALK_MAX_WORDS = 32,
    ANIMAL_TALK_MAX_COLOURS = 16,
    ANIMAL_TALK_MAX_PARTS = 16
};

enum AnimalTalkRhythmColour
{
    ANIMAL_TALK_BLUE, ANIMAL_TALK_RED, ANIMAL_TALK_GOLD, ANIMAL_TALK_RHYTHM_COLOUR_COUNT
};

extern const char* const AnimalTalk_rhythm_colour_names[ANIMAL_TALK_RHYTHM_COLOUR_COUNT];

struct AnimalTalkColour
{
    char name[24];
    uint32_t rgb;
};

struct AnimalTalkWord
{
    char name[24];
    char gloss[48];
    char wav[160];
    int colours[2];
    int learned;
};

struct AnimalTalkCluePart
{
    int word_count;
    int words[ANIMAL_TALK_MAX_WORDS];
};

struct AnimalTalkVocabulary
{
    int block_length;
    int sign_ms;
    int word_gap_ms;
    int part_gap_ms;
    int colour_count;
    struct AnimalTalkColour colours[ANIMAL_TALK_MAX_COLOURS];
    uint32_t rhythm_colours[ANIMAL_TALK_RHYTHM_COLOUR_COUNT];
    int word_count;
    struct AnimalTalkWord words[ANIMAL_TALK_MAX_WORDS];
    int part_count;
    struct AnimalTalkCluePart parts[ANIMAL_TALK_MAX_PARTS];
};

int AnimalTalk_load_vocabulary(const char* path, struct AnimalTalkVocabulary* vocabulary);

#endif
