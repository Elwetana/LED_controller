#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "fakeled.h"
#include "common_source.h"
#include "animal_talk_source.h"
#include "animal_talk_test.h"

static FILE* trace_file;
static FILE* pcm_file;
static volatile sig_atomic_t running = 1;

static uint64_t now_ns(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

void AnimalTalkTest_trace(const char* type, const char* fields, ...)
{
    fprintf(trace_file, "{\"type\":\"%s\",\"ns\":%llu,", type, (unsigned long long)now_ns());
    va_list args;
    va_start(args, fields);
    vfprintf(trace_file, fields, args);
    va_end(args);
    fputs("}\n", trace_file);
}

void AnimalTalkTest_pcm(const int16_t* samples, int frames)
{
    if (fwrite(samples, 2 * sizeof(*samples), frames, pcm_file) != (size_t)frames)
        running = 0;
}

static void stop(int signal_number)
{
    (void)signal_number;
    running = 0;
}

static void wait_ms(int ms)
{
    struct timespec delay = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&delay, NULL);
}

int main(int argc, char** argv)
{
    if (argc != 7)
        return 2;
    trace_file = fopen(argv[1], "w");
    pcm_file = fopen(argv[2], "wb");
    if (!trace_file || !pcm_file)
        return 1;
    setvbuf(trace_file, NULL, _IOFBF, 64 * 1024);
    setvbuf(pcm_file, NULL, _IOFBF, 64 * 1024);
    signal(SIGTERM, stop);
    signal(SIGINT, stop);

    int interval = atoi(argv[3]);
    int speed = atoi(argv[4]);
    int stall_every = atoi(argv[5]);
    int stall_ms = atoi(argv[6]);
    AnimalTalkTest_trace("run", "\"update_ms\":%d,\"speed\":%d,\"stall_every\":%d,\"stall_ms\":%d",
                         interval, speed, stall_every, stall_ms);
    ws2811_led_t leds[24] = {0};
    ws2811_t strip = {0};
    strip.channel[0].leds = leds;
    uint64_t started = now_ns();
    animal_talk_source.construct();
    animal_talk_source.init(24, 1, started);
    for (int i = 0; running; ++i)
    {
        if (stall_every && i && i % stall_every == 0)
        {
            AnimalTalkTest_trace("stall", "\"ms\":%d", stall_ms);
            wait_ms(stall_ms);
        }
        animal_talk_source.current_time = started + (now_ns() - started) * speed;
        animal_talk_source.update(i, &strip);
        wait_ms(interval);
    }
    animal_talk_source.destruct();
    int trace_error = fclose(trace_file);
    int pcm_error = fclose(pcm_file);
    return trace_error || pcm_error;
}
