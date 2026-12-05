#ifndef LED_CONTROLLER_ANIMAL_TALK_ROUNDS_H
#define LED_CONTROLLER_ANIMAL_TALK_ROUNDS_H

#include <stdint.h>

enum { ANIMAL_TALK_MAX_NOTES = 64, ANIMAL_TALK_MAX_PLAYERS = 6 };

struct AnimalTalkNote
{
    int player;
    uint64_t offset_frames;
    uint64_t duration_frames;
};

struct AnimalTalkRound
{
    int number;
    int player_count;
    char backing[160];
    uint64_t start_frame;
    uint64_t end_frame;
    uint64_t tolerance_frames;
    uint64_t beat_frames;
    int note_count;
    struct AnimalTalkNote notes[ANIMAL_TALK_MAX_NOTES];
};

int AnimalTalk_load_rounds(const char* path, struct AnimalTalkRound* rounds);

#endif
