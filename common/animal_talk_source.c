#define _CRT_SECURE_NO_WARNINGS

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <czmq.h>

#ifdef __linux__
#include "ws2811.h"
#else
#include "fakeled.h"
#endif

#include "common_source.h"
#include "animal_talk_source.h"
#include "sound_player.h"

enum {
    BEAT_FRAMES = SOUND_PLAYER_SAMPLE_RATE / 2, /* 120 BPM */
    PLAYER_COUNT = 2,
    TOKEN_LENGTH = 32
};

static const struct {
    const char *assignment;
    ws2811_led_t colour;
} parts[PLAYER_COUNT] = {
    {"{\"result\":\"ok\",\"note\":\"C5\",\"colour\":\"#2674ff\"}", 0x2674ff},
    {"{\"result\":\"ok\",\"note\":\"G5\",\"colour\":\"#ff4526\"}", 0xff4526}
};

static struct {
    void *context;
    void *reply;
    int ready;
    int owns_audio;
    char tokens[PLAYER_COUNT][TOKEN_LENGTH + 1];
    ws2811_led_t shown_colour;
} prototype;

static const char *handle_request(const char *request, int size)
{
    if (!prototype.ready)
        return "{\"result\":\"audio_unavailable\"}";

    const char *token = memchr(request, ' ', size);
    if (!token || request + size - token != TOKEN_LENGTH + 1)
        return "{\"result\":\"invalid\"}";
    int action_length = (int)(token++ - request);
    if (strspn(token, "0123456789abcdef") != TOKEN_LENGTH)
        return "{\"result\":\"invalid\"}";

    int player = -1;
    int free_slot = -1;
    for (int i = 0; i < PLAYER_COUNT; ++i)
    {
        if (!strcmp(prototype.tokens[i], token))
            player = i;
        if (!prototype.tokens[i][0] && free_slot < 0)
            free_slot = i;
    }

    if (action_length == 4 && !memcmp(request, "join", 4))
    {
        if (player < 0)
        {
            if (free_slot < 0)
                return "{\"result\":\"full\"}";
            player = free_slot;
            memcpy(prototype.tokens[player], token, TOKEN_LENGTH + 1);
        }
        return parts[player].assignment;
    }

    if (player < 0)
        return "{\"result\":\"join_required\"}";
    if (action_length == 5 && !memcmp(request, "leave", 5))
    {
        prototype.tokens[player][0] = '\0';
        return "{\"result\":\"ok\"}";
    }
    if (action_length != 3 || memcmp(request, "tap", 3))
        return "{\"result\":\"invalid\"}";

    uint64_t start_frame = SoundPlayer_next_sampled_frame();
    uint64_t end_frame = (start_frame / BEAT_FRAMES + 1) * BEAT_FRAMES;
    SoundPlayer_trigger_sample(player, start_frame, end_frame);
    return "{\"result\":\"ok\"}";
}

static void poll_requests(void)
{
    if (!prototype.reply)
        return;
    /* Bound work on the LED thread even if clients keep sending. */
    for (int i = 0; i < 8; ++i)
    {
        char request[64];
        int size = zmq_recv(prototype.reply, request, sizeof(request) - 1, ZMQ_DONTWAIT);
        if (size < 0)
            return;
        const char *response = "{\"result\":\"invalid\"}";
        if ((size_t)size < sizeof(request) && !memchr(request, '\0', size))
        {
            request[size] = '\0';
            response = handle_request(request, size);
        }
        zmq_send(prototype.reply, response, strlen(response), 0);
    }
}

static int AnimalTalk_update(int frame, ws2811_t *strip)
{
    (void)frame;
    poll_requests();
    int part = SoundPlayer_play_sampled_loop(animal_talk_source.current_time);
    if (part < 0)
    {
        prototype.ready = 0;
        part = 0;
    }
    ws2811_led_t colour = part ? parts[part - 1].colour : 0;
    if (colour == prototype.shown_colour)
        return 0;
    prototype.shown_colour = colour;
    for (int i = 0; i < animal_talk_source.n_leds; ++i)
        strip->channel[0].leds[i] = colour;
    return 1;
}

static void AnimalTalk_destruct(void)
{
    if (prototype.reply)
        zmq_close(prototype.reply);
    if (prototype.context)
        zmq_ctx_term(prototype.context);
    if (prototype.owns_audio)
        SoundPlayer_destruct();
    memset(&prototype, 0, sizeof(prototype));
}

static void AnimalTalk_init(int n_leds, int time_speed, uint64_t now)
{
    BasicSource_init(&animal_talk_source, n_leds, time_speed, NULL, now);
    prototype.shown_colour = (ws2811_led_t)-1;
    prototype.context = zmq_ctx_new();
    if (prototype.context)
        prototype.reply = zmq_socket(prototype.context, ZMQ_REP);
    const int linger = 0;
    if (!prototype.reply ||
        zmq_setsockopt(prototype.reply, ZMQ_LINGER, &linger, sizeof(linger)) ||
        zmq_bind(prototype.reply, "tcp://127.0.0.1:5557"))
    {
        fprintf(stderr, "Animal Talk cannot open controller endpoint: %s\n", zmq_strerror(zmq_errno()));
        AnimalTalk_destruct();
        prototype.shown_colour = (ws2811_led_t)-1;
        return;
    }

    static const char* const note_paths[PLAYER_COUNT] =
    {
        "sound/animal_talk/c5.wav", "sound/animal_talk/g5.wav"
    };
    const char* device = getenv("ANIMAL_TALK_PCM");
    if (device && !*device)
        device = NULL;
    prototype.ready = SoundPlayer_start_sampled_loop("sound/animal_talk/backing.wav",
                                                     note_paths, PLAYER_COUNT, BEAT_FRAMES,
                                                     device, now);
    prototype.owns_audio = prototype.ready;
}

static void AnimalTalk_construct(void)
{
    BasicSource_construct(&animal_talk_source);
    animal_talk_source.init = AnimalTalk_init;
    animal_talk_source.update = AnimalTalk_update;
    animal_talk_source.destruct = AnimalTalk_destruct;
}

BasicSource animal_talk_source = { .construct = AnimalTalk_construct };
