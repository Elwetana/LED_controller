#ifndef LED_CONTROLLER_ANIMAL_TALK_ROUNDS_H
#define LED_CONTROLLER_ANIMAL_TALK_ROUNDS_H

#include <stdint.h>

#include "sound_player.h"

enum
{
    ANIMAL_TALK_MAX_NOTES = 64,
    ANIMAL_TALK_MAX_PITCHES = 64,
    ANIMAL_TALK_PITCH_NAME_SIZE = 24,
    ANIMAL_TALK_MAX_ROUNDS = 32,
    ANIMAL_TALK_MAX_BEATS_PER_BAR = 16,
    ANIMAL_TALK_MAX_TICKS_PER_BEAT = 4,
    ANIMAL_TALK_MIN_DIFFICULTY = 1,
    ANIMAL_TALK_MAX_DIFFICULTY = 5
};

struct AnimalTalkPitch
{
    char name[ANIMAL_TALK_PITCH_NAME_SIZE];
    char wav[160];
};

struct AnimalTalkNote
{
    int pitch;
    uint64_t offset_frames;
    uint64_t duration_frames;
};

struct AnimalTalkRound
{
    int number;
    int difficulty;
    char backing[160];
    char vocal[160];
    int reward_backing_gain_percent;
    int reward_vocal_gain_percent;
    uint64_t start_frame;
    uint64_t end_frame;
    uint64_t reward_start_frame;
    uint64_t reward_end_frame;
    uint64_t tolerance_frames;
    uint64_t beat_frames;
    int beats_per_bar;
    int ticks_per_beat;
    int note_count;
    struct AnimalTalkNote notes[ANIMAL_TALK_MAX_NOTES];
};

struct AnimalTalkRounds
{
    int count;
    int pitch_count;
    struct SoundPlayerEnvelope envelope;
    struct AnimalTalkPitch pitches[ANIMAL_TALK_MAX_PITCHES];
    struct AnimalTalkRound entries[ANIMAL_TALK_MAX_ROUNDS];
};

int AnimalTalk_load_rounds(const char* path, struct AnimalTalkRounds* rounds);

#endif
