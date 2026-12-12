#ifndef LED_CONTROLLER_ANIMAL_TALK_VOCABULARY_H
#define LED_CONTROLLER_ANIMAL_TALK_VOCABULARY_H

#include <stdint.h>

enum
{
    ANIMAL_TALK_MAX_WORDS = 32,
    ANIMAL_TALK_MAX_COLOURS = 16,
    ANIMAL_TALK_COLOUR_NAME_SIZE = 24,
    ANIMAL_TALK_MAX_CLUES = 16,
    ANIMAL_TALK_MAX_SIGNS = 512,
    ANIMAL_TALK_OPEN_GROUP = ANIMAL_TALK_MAX_WORDS,
    ANIMAL_TALK_CLOSE_GROUP
};


struct AnimalTalkColour
{
    char name[ANIMAL_TALK_COLOUR_NAME_SIZE];
    uint32_t rgb;
};

struct AnimalTalkPalette
{
    int count;
    struct AnimalTalkColour colours[ANIMAL_TALK_MAX_COLOURS];
};

struct AnimalTalkWord
{
    char name[24];
    char gloss[48];
    char wav[160];
    char entish_wav[160];
    int colours[2];
    int learned;
    int teachable;
};

struct AnimalTalkClueSign
{
    int sign;
    int part_start;
};

struct AnimalTalkClue
{
    char id[24];
    int sign_count;
    struct AnimalTalkClueSign signs[ANIMAL_TALK_MAX_SIGNS];
};

struct AnimalTalkReveal
{
    char wav[160];
    int announcement_wait_ms;
    int sign_wait_ms;
    int wave_ms;
    int fade_ms;
};

struct AnimalTalkVocabulary
{
    int block_length;
    int sign_ms;
    int word_gap_ms;
    int part_gap_ms;
    int note_gap_ms;
    struct AnimalTalkPalette language;
    struct AnimalTalkPalette rhythm;
    int word_count;
    struct AnimalTalkWord words[ANIMAL_TALK_MAX_WORDS];
    int teachable_count;
    char intro_wav[160];
    struct AnimalTalkReveal reveal;
    char join_prompt[96];
    int has_groups;
    int group_colours[2][2];
    int clue_count;
    struct AnimalTalkClue clues[ANIMAL_TALK_MAX_CLUES];
};

int AnimalTalk_find_word(const struct AnimalTalkVocabulary* vocabulary, const char* name);
int AnimalTalk_find_clue(const struct AnimalTalkVocabulary* vocabulary, const char* id);
int AnimalTalk_load_vocabulary(const char* path, struct AnimalTalkVocabulary* vocabulary);

#endif
