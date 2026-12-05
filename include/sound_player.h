#ifndef LED_CONTROLLER_SOUND_PLAYER_H
#define LED_CONTROLLER_SOUND_PLAYER_H

#include <stdint.h>

#define SOUND_PLAYER_SAMPLE_RATE 44100

typedef struct SoundClip SoundClip;

enum SoundVoice
{
    SOUND_BACKING,
    SOUND_EFFECT,
    SOUND_VOICE_COUNT
};

struct SoundPlayerCue
{
    SoundClip* clip;
    uint64_t start_frame;
    uint64_t end_frame; /* Exclusive. Zero uses the clip's natural end. */
    int loop;           /* With a zero end frame, loop until replaced. */
    uint64_t clip_start_frame; /* Source frame in the normalized clip. */
    unsigned int tag; /* Caller-defined effect ID. Zero leaves the cue untagged. */
};

/* Clips are cached by path and remain valid until SoundPlayer_destruct. */
SoundClip* SoundPlayer_load_clip(const char* path);
uint64_t SoundPlayer_clip_frames(SoundClip* clip);
int SoundPlayer_init(const char* device, uint64_t now_ns);
void SoundPlayer_destruct(void);
int SoundPlayer_update(uint64_t now_ns);

/* Starts on the first frame that has yet to be submitted. */
void SoundPlayer_play(enum SoundVoice voice, SoundClip* clip, int loop);
/* Cues are in start-frame order and remain valid until this voice is replaced.
 * The latest cue replaces the prior cue on the same voice.
 */
void SoundPlayer_schedule(enum SoundVoice voice, const struct SoundPlayerCue* cues, int count);
void SoundPlayer_set_effect_backing_shift(unsigned int shift);
int SoundPlayer_voice_playing(enum SoundVoice voice);
uint64_t SoundPlayer_played_frames(enum SoundVoice voice);
/* Returns the effect tag at the playback position, or zero when no tag is audible. */
unsigned int SoundPlayer_audible_tag(void);
uint64_t SoundPlayer_audible_frame(void);
uint64_t SoundPlayer_next_frame(void);

#endif
