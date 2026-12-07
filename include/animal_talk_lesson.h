#ifndef LED_CONTROLLER_ANIMAL_TALK_LESSON_H
#define LED_CONTROLLER_ANIMAL_TALK_LESSON_H

#include "animal_talk_rounds.h"

enum { ANIMAL_TALK_MAX_PLAYERS = 6, ANIMAL_TALK_PADS_PER_PLAYER = 2 };

struct AnimalTalkPad
{
    int pitch;
    int colour;
};

struct AnimalTalkPads
{
    int count;
    struct AnimalTalkPad entries[ANIMAL_TALK_PADS_PER_PLAYER];
};

struct AnimalTalkAssignedNote
{
    int player;
    int pad;
};

struct AnimalTalkLesson
{
    struct AnimalTalkPads players[ANIMAL_TALK_MAX_PLAYERS];
    struct AnimalTalkAssignedNote notes[ANIMAL_TALK_MAX_NOTES];
};

/* The plan uses consecutive player and colour indices. */
int AnimalTalk_assign_pads(const struct AnimalTalkRound* round, int players, int colours,
                           struct AnimalTalkLesson* lesson);

#endif
