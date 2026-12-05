#ifndef __SOUND_PLAYER_H__
#define __SOUND_PLAYER_H__

#include <stdint.h>

#define SOUND_PLAYER_SAMPLE_RATE 44100


enum ESoundEffects
{
	SE_Reward01,
	SE_Reward02,
	SE_Reward03,
	SE_Reward04,
	SE_Player1,
	SE_Player2,
	SE_Player3,
	SE_Player4,
	SE_GetReady,
	SE_PressStart,
	SE_Lose,
	SE_Win,
	SE_WinGame,
	SE_M3_BulletFired,
	SE_M3_BallImpact,
	SE_M3_JewelsDing01,
	SE_M3_JewelsDing02,
	SE_M3_JewelsDing03,
	SE_M3_Tick,
	SE_M3_Fanfare,
	SE_N_EFFECTS
};

/*!
 * @brief Init hardware and start to play
 * @param samplerate sample per seconds, typicall 44100
 * @param channels mono/stereo, 1 or 2
 * @param frame_time desired length of one update in us
 * @param fileToPlay path to the file to starty playing
 */
void SoundPlayer_start(char* filename);
void SoundPlayer_start_looped(char* filename);

void SoundPlayer_init(int frame_time);

/*!
 * @brief keep playing the current file
 * @return -1 when nothing is playing, -2 when only effect is playing, elapsed time in track in us 
 */
long SoundPlayer_play(enum ESoundEffects new_effect);
enum ESoundEffects SoundPlayer_get_current_effect();

void SoundPlayer_stop();

void SoundPlayer_destruct();

/* Preload a beat-aligned backing loop and lead samples at least one beat long. */
int SoundPlayer_start_sampled_loop(const char* backing_path, const char* const* note_paths,
                                   int note_count, unsigned int beat_frames,
                                   const char* pcm_device, uint64_t now_ns);
/* The next frame that can accept a trigger, on the loop's absolute sample timeline. */
uint64_t SoundPlayer_next_sampled_frame(void);
/* Replace the current lead voice at start_frame. End_frame is exclusive. */
void SoundPlayer_trigger_sample(int note_index, uint64_t start_frame, uint64_t end_frame);
/* Return the audible note index plus one, zero for silence, or -1 on playback failure. */
int SoundPlayer_play_sampled_loop(uint64_t now_ns);

#endif /* __SOUND_PLAYER_H */
