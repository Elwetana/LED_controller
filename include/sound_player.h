#ifndef LED_CONTROLLER_SOUND_PLAYER_H
#define LED_CONTROLLER_SOUND_PLAYER_H

#include <stdint.h>

#define SOUND_PLAYER_SAMPLE_RATE 44100
#define SOUND_PLAYER_MAX_CUE_GAIN_PERCENT 400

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
    int gain_percent; /* 100 plays the cue at its original level. */
};

struct SoundPlayerEnvelope
{
    uint32_t attack_frames;
    uint32_t decay_frames;
    uint32_t release_frames;
    unsigned int sustain_percent;
    unsigned int gain_percent;
};

/* Clips are cached by path and remain valid until SoundPlayer_destruct. */
SoundClip* SoundPlayer_load_clip(const char* path);
uint64_t SoundPlayer_clip_frames(SoundClip* clip);
/* buffer_ms is the capacity for prebuffered cues. Zero keeps the normal interactive buffer. */
int SoundPlayer_init(const char* device, uint64_t now_ns, unsigned int buffer_ms);
void SoundPlayer_destruct(void);
int SoundPlayer_update(uint64_t now_ns);
/* Queue extra audio for scheduled cues up to end_frame. Pass zero to end prebuffering. */
void SoundPlayer_buffer_through(uint64_t end_frame);

/* Starts on the first frame that has yet to be submitted. */
void SoundPlayer_play(enum SoundVoice voice, SoundClip* clip, int loop);
/* Cues are in start-frame order and remain valid until this voice is replaced.
 * The latest cue replaces the prior cue on the same voice.
 */
void SoundPlayer_schedule(enum SoundVoice voice, const struct SoundPlayerCue* cues, int count);
/* Queue an overlapping effect in onset order. The cue end is note-off.
 * The tag ends at tag_end_frame, independently of note-off and release.
 */
int SoundPlayer_queue_note(struct SoundPlayerCue cue, const struct SoundPlayerEnvelope* envelope, uint64_t tag_end_frame);
uint64_t SoundPlayer_notes_end(void);
void SoundPlayer_clear_notes(void);
void SoundPlayer_set_effect_backing_shift(unsigned int shift);
int SoundPlayer_voice_playing(enum SoundVoice voice);
uint64_t SoundPlayer_played_frames(enum SoundVoice voice);
/* Returns the effect tag at the playback position, or zero when no tag is active. */
unsigned int SoundPlayer_audible_tag(void);
uint64_t SoundPlayer_audible_frame(void);
uint64_t SoundPlayer_next_frame(void);

#endif
