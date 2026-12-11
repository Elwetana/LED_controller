#ifndef LED_CONTROLLER_ANIMAL_TALK_TEST_H
#define LED_CONTROLLER_ANIMAL_TALK_TEST_H

#include <stdint.h>

void AnimalTalkTest_trace(const char* type, const char* fields, ...) __attribute__((format(printf, 2, 3)));
void AnimalTalkTest_pcm(const int16_t* samples, int frames);
int AnimalTalkTest_pending_notes(void);

#endif
