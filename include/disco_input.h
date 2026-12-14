#ifndef LED_CONTROLLER_DISCO_INPUT_H
#define LED_CONTROLLER_DISCO_INPUT_H

#include <stdint.h>

enum { DISCO_RATE = 48000, DISCO_FRAMES = 1024, DISCO_CHANNELS = 2 };
#define DISCO_SOCKET "/run/led-disco.sock"

enum DiscoMode { DISCO_LINE, DISCO_DIGITAL, DISCO_AUTO };
void DiscoInput_select(enum DiscoMode mode);
void DiscoInput_close(void);
/* Accumulate complete stereo blocks without waiting for audio. */
int DiscoInput_read(int16_t* stereo, uint64_t now_ns, int* reset);

#endif
