/* Run against a memory LED strip. The only device accessed is the audio input. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "ws2811.h"
#include "common_source.h"
#include "disco_source.h"
#include "disco_input.h"

static SourceColors* colors[N_SOURCE_TYPES];
SourceConfig source_config = { .colors = colors };

static uint64_t now_ns(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000000000ULL + now.tv_nsec;
}

int main(int argc, char** argv)
{
    assert(argc == 2);
    ws2811_led_t leds[200] = {0};
    ws2811_t strip = {0};
    strip.channel[0].leds = leds;
    BasicSource* source = &disco_source.basic_source;
    source->construct();
    source->init(200, 1, now_ns());
    for (int i = 0; i < 15; ++i)
        source->gradient.colors[i] = 0xff0000u + i * 0x100u;
    source->process_message(argv[1]);
    unsigned int renders = 0;
    uint64_t start = now_ns();
    int frames = 0;
    while (now_ns() - start < 3000000000ULL)
    {
        source->current_time = now_ns();
        if (source->update(++frames, &strip) && leds[0])
        {
            assert(leds[0] == leds[199]);
            ++renders;
        }
        usleep(20000);
    }
    unsigned int samples = disco_source.aubio_tempo ?
        aubio_tempo_get_total_frames(disco_source.aubio_tempo) : 0;
    printf("%s: %d LED ticks, %u audio frames, %u lit updates\n", argv[1], frames, samples, renders);
    source->destruct();
    assert(frames > 100);
    if (!strcmp(argv[1], "mode?line"))
        assert(samples > 96000);
    else if (!strcmp(argv[1], "mode?digital"))
        assert(renders > 50 && samples > 85000);
    else
        assert(renders && samples);
    return 0;
}
