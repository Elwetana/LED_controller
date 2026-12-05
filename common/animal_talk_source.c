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

enum
{
    BEAT_FRAMES = SOUND_PLAYER_SAMPLE_RATE / 2, /* 120 BPM */
    BAR_FRAMES = 4 * BEAT_FRAMES,
    PLAYER_COUNT = 2,
    TICK_SAMPLE = PLAYER_COUNT,
    TICK_FRAMES = SOUND_PLAYER_SAMPLE_RATE * 35 / 1000,
    MATCH_WINDOW_FRAMES = SOUND_PLAYER_SAMPLE_RATE * 150 / 1000,
    TOKEN_LENGTH = 32
};

enum RoundPhase
{
    TRYOUT, DEMONSTRATION, READY, PRACTICE, COUNT_IN, RESPONSE, RESULT
};

static const char* const phase_names[] =
{
    "tryout", "demo", "ready", "practice", "count_in", "response", "result"
};

static const struct
{
    const char* note;
    const char* phone_colour;
    ws2811_led_t colour;
} parts[PLAYER_COUNT] =
{
    {"C5", "#2674ff", 0x2674ff},
    {"G5", "#ff4526", 0xff4526}
};

static const struct
{
    int player;
    int start_frame;
    int duration_frames;
} phrase[] =
{
    {0, 0, BEAT_FRAMES},
    {1, BEAT_FRAMES, BEAT_FRAMES},
    {0, 2 * BEAT_FRAMES, BEAT_FRAMES}
};

enum { PHRASE_LENGTH = sizeof(phrase) / sizeof(phrase[0]) };

static struct
{
    void* context;
    void* reply;
    int ready;
    int owns_audio;
    char tokens[PLAYER_COUNT][TOKEN_LENGTH + 1];
    int lead_player;
    enum RoundPhase phase;
    SoundClip* backing;
    SoundClip* sounds[PLAYER_COUNT + 1];
    struct SoundPlayerCue backing_cue;
    struct SoundPlayerCue live_cue;
    struct SoundPlayerCue cues[PHRASE_LENGTH > 4 ? PHRASE_LENGTH : 4];
    uint64_t backing_start;
    uint64_t section_end;
    uint64_t round_id;
    int matched[PHRASE_LENGTH];
    int timing_ms[PHRASE_LENGTH];
    unsigned int extra;
    char report[384];
    ws2811_led_t shown_colour;
} game;

static int joined_players(void)
{
    int count = 0;
    for (int i = 0; i < PLAYER_COUNT; ++i)
        count += game.tokens[i][0] != '\0';
    return count;
}

static void show_state(char* response, size_t size, int player)
{
    snprintf(response, size,
             "{\"result\":\"ok\",\"note\":\"%s\",\"colour\":\"%s\",\"phase\":\"%s\","
             "\"leader\":%s,\"has_leader\":%s,\"players\":%d,\"round_id\":\"%llu\"}",
             parts[player].note, parts[player].phone_colour, phase_names[game.phase],
             player == game.lead_player ? "true" : "false",
             game.lead_player >= 0 ? "true" : "false", joined_players(),
             (unsigned long long)game.round_id);
}

static void schedule_section(int cue_count, uint64_t backing_start, uint64_t backing_end)
{
    game.backing_cue = (struct SoundPlayerCue){game.backing, backing_start, backing_end, 0};
    SoundPlayer_schedule(SOUND_BACKING, &game.backing_cue, backing_end > backing_start ? 1 : 0);
    SoundPlayer_schedule(SOUND_EFFECT, game.cues, cue_count);
}

static void trigger_note(int player, uint64_t start, uint64_t end)
{
    game.live_cue = (struct SoundPlayerCue){game.sounds[player], start, end, 0};
    SoundPlayer_schedule(SOUND_EFFECT, &game.live_cue, 1);
}


static void start_demo(void)
{
    game.backing_start = SoundPlayer_next_frame();
    game.section_end = game.backing_start + BAR_FRAMES;
    for (int i = 0; i < PHRASE_LENGTH; ++i)
    {
        uint64_t start = game.backing_start + phrase[i].start_frame;
        game.cues[i] = (struct SoundPlayerCue){game.sounds[phrase[i].player], start, start + phrase[i].duration_frames, 0};
    }
    schedule_section(PHRASE_LENGTH, game.backing_start, game.section_end);
    game.phase = DEMONSTRATION;
}

static void start_response(void)
{
    uint64_t count_in_start = SoundPlayer_next_frame();
    for (int i = 0; i < 4; ++i)
    {
        uint64_t start = count_in_start + i * BEAT_FRAMES;
        game.cues[i] = (struct SoundPlayerCue){game.sounds[TICK_SAMPLE], start, start + TICK_FRAMES, 0};
    }
    game.backing_start = count_in_start + BAR_FRAMES;
    game.section_end = game.backing_start + BAR_FRAMES;
    game.round_id = animal_talk_source.current_time;
    memset(game.matched, 0, sizeof(game.matched));
    game.extra = 0;
    schedule_section(4, game.backing_start, game.section_end);
    game.phase = COUNT_IN;
}

static void finish_response(void)
{
    int matches = 0;
    char timings[PHRASE_LENGTH][16];
    for (int i = 0; i < PHRASE_LENGTH; ++i)
    {
        if (game.matched[i])
        {
            matches++;
            snprintf(timings[i], sizeof(timings[i]), "%d", game.timing_ms[i]);
        }
        else
            strcpy(timings[i], "null");
    }

    int length = snprintf(game.report, sizeof(game.report),
                          "{\"result\":\"complete\",\"round_id\":\"%llu\",\"score\":"
                          "{\"matched\":%d,\"expected\":%d,\"missed\":%d,\"extra\":%u,\"timing_ms\":[",
                          (unsigned long long)game.round_id, matches, PHRASE_LENGTH,
                          PHRASE_LENGTH - matches, game.extra);
    for (int i = 0; i < PHRASE_LENGTH; ++i)
        length += snprintf(game.report + length, sizeof(game.report) - length,
                           "%s%s", i ? "," : "", timings[i]);
    snprintf(game.report + length, sizeof(game.report) - length, "]}}");

    schedule_section(0, 0, 0);
    game.phase = RESULT;
}

static const char* play_tap(int player, char* response, size_t size)
{
    if (game.phase == DEMONSTRATION || game.phase == COUNT_IN)
        return "{\"result\":\"ignored\"}";
    if (game.phase != TRYOUT && game.phase != PRACTICE && game.phase != RESPONSE)
        return "{\"result\":\"ignored\"}";

    uint64_t start = SoundPlayer_next_frame();
    if (game.phase != RESPONSE)
    {
        trigger_note(player, start, start + BEAT_FRAMES);
        return "{\"result\":\"ok\"}";
    }

    if (start < game.section_end)
    {
        uint64_t beats = (start - game.backing_start) / BEAT_FRAMES;
        trigger_note(player, start, game.backing_start + (beats + 1) * BEAT_FRAMES);
    }
    int64_t frame = (int64_t)SoundPlayer_audible_frame() - (int64_t)game.backing_start;
    for (int i = 0; i < PHRASE_LENGTH; ++i)
    {
        int64_t delta = frame - phrase[i].start_frame;
        if (phrase[i].player == player && !game.matched[i] &&
            delta >= -MATCH_WINDOW_FRAMES && delta <= MATCH_WINDOW_FRAMES)
        {
            game.matched[i] = 1;
            game.timing_ms[i] = (int)(delta * 1000 / SOUND_PLAYER_SAMPLE_RATE);
            snprintf(response, size,
                     "{\"result\":\"ok\",\"round_id\":\"%llu\",\"tap\":\"matched\","
                     "\"event\":%d,\"timing_ms\":%d}",
                     (unsigned long long)game.round_id, i + 1, game.timing_ms[i]);
            return response;
        }
    }

    game.extra++;
    snprintf(response, size, "{\"result\":\"ok\",\"round_id\":\"%llu\",\"tap\":\"extra\"}",
             (unsigned long long)game.round_id);
    return response;
}

static const char* handle_request(char* request, char* response, size_t size)
{
    if (!game.ready)
        return "{\"result\":\"audio_unavailable\"}";
    if (!strcmp(request, "report"))
        return game.report[0] ? game.report : "{\"result\":\"pending\"}";

    char* token = strchr(request, ' ');
    if (!token || strlen(token + 1) != TOKEN_LENGTH ||
        strspn(token + 1, "0123456789abcdef") != TOKEN_LENGTH)
        return "{\"result\":\"invalid\"}";
    *token++ = '\0';

    int player = -1;
    int free_slot = -1;
    for (int i = 0; i < PLAYER_COUNT; ++i)
    {
        if (!strcmp(game.tokens[i], token))
            player = i;
        if (!game.tokens[i][0] && free_slot < 0)
            free_slot = i;
    }

    int start = !strcmp(request, "start");
    if (start || !strcmp(request, "join"))
    {
        if (player < 0)
        {
            if (free_slot < 0)
                return "{\"result\":\"full\"}";
            player = free_slot;
            memcpy(game.tokens[player], token, TOKEN_LENGTH + 1);
        }
        if (start && game.lead_player < 0)
            game.lead_player = player;
    }
    else if (player < 0)
        return "{\"result\":\"join_required\"}";
    else if (!strcmp(request, "leave"))
    {
        game.tokens[player][0] = '\0';
        if (player == game.lead_player)
            game.lead_player = -1;
        if (game.phase == COUNT_IN || game.phase == RESPONSE)
        {
            snprintf(game.report, sizeof(game.report), "{\"result\":\"cancelled\",\"round_id\":\"%llu\"}",
                     (unsigned long long)game.round_id);
        }
        schedule_section(0, 0, 0);
        game.phase = TRYOUT;
        return "{\"result\":\"ok\"}";
    }
    else if (!strcmp(request, "tap"))
        return play_tap(player, response, size);
    else if (strcmp(request, "status"))
    {
        if (player != game.lead_player)
            return "{\"result\":\"leader_only\"}";
        if (joined_players() != PLAYER_COUNT)
            return "{\"result\":\"waiting_for_players\"}";

        if (!strcmp(request, "demo") &&
            (game.phase == TRYOUT || game.phase == READY || game.phase == PRACTICE || game.phase == RESULT))
            start_demo();
        else if (!strcmp(request, "tryout") && (game.phase == READY || game.phase == RESULT))
            game.phase = PRACTICE;
        else if (!strcmp(request, "play") &&
                 (game.phase == READY || game.phase == PRACTICE || game.phase == RESULT))
            start_response();
        else
            return "{\"result\":\"wrong_phase\"}";
    }

    show_state(response, size, player);
    return response;
}

static void poll_requests(void)
{
    if (!game.reply)
        return;
    /* Bound work on the LED thread even if clients keep sending. */
    for (int i = 0; i < 8; ++i)
    {
        char request[64];
        int size = zmq_recv(game.reply, request, sizeof(request) - 1, ZMQ_DONTWAIT);
        if (size < 0)
            return;
        char buffer[384];
        const char* response = "{\"result\":\"invalid\"}";
        if ((size_t)size < sizeof(request) && !memchr(request, '\0', size))
        {
            request[size] = '\0';
            response = handle_request(request, buffer, sizeof(buffer));
        }
        zmq_send(game.reply, response, strlen(response), 0);
    }
}

static int AnimalTalk_update(int frame, ws2811_t* strip)
{
    (void)frame;
    if (game.ready && !SoundPlayer_update(animal_talk_source.current_time))
        game.ready = 0;

    uint64_t audible = SoundPlayer_audible_frame();
    if (game.phase == DEMONSTRATION && audible >= game.section_end)
        game.phase = READY;
    if (game.phase == COUNT_IN && audible >= game.backing_start)
        game.phase = RESPONSE;
    if (game.phase == RESPONSE && audible >= game.section_end)
        finish_response();

    poll_requests();

    SoundClip* sounding = SoundPlayer_audible_effect();
    ws2811_led_t colour = 0;
    for (int i = 0; sounding && i < PLAYER_COUNT; ++i)
        if (sounding == game.sounds[i])
            colour = parts[i].colour;
    if (colour == game.shown_colour)
        return 0;
    game.shown_colour = colour;
    for (int i = 0; i < animal_talk_source.n_leds; ++i)
        strip->channel[0].leds[i] = colour;
    return 1;
}

static void AnimalTalk_destruct(void)
{
    if (game.reply)
        zmq_close(game.reply);
    if (game.context)
        zmq_ctx_term(game.context);
    if (game.owns_audio)
        SoundPlayer_destruct();
    memset(&game, 0, sizeof(game));
}

static void AnimalTalk_init(int n_leds, int time_speed, uint64_t now)
{
    BasicSource_init(&animal_talk_source, n_leds, time_speed, NULL, now);
    game.lead_player = -1;
    game.shown_colour = (ws2811_led_t)-1;
    game.context = zmq_ctx_new();
    if (game.context)
        game.reply = zmq_socket(game.context, ZMQ_REP);
    const int linger = 0;
    if (!game.reply ||
        zmq_setsockopt(game.reply, ZMQ_LINGER, &linger, sizeof(linger)) ||
        zmq_bind(game.reply, "tcp://127.0.0.1:5557"))
    {
        fprintf(stderr, "Animal Talk cannot open controller endpoint: %s\n", zmq_strerror(zmq_errno()));
        AnimalTalk_destruct();
        game.shown_colour = (ws2811_led_t)-1;
        return;
    }

    static const char* const note_paths[] =
    {
        "sound/animal_talk/c5.wav", "sound/animal_talk/g5.wav", "sound/animal_talk/tick.wav"
    };
    const char* device = getenv("ANIMAL_TALK_PCM");
    if (device && !*device)
        device = NULL;
    game.owns_audio = SoundPlayer_init(device, now);
    if (!game.owns_audio)
        return;

    game.backing = SoundPlayer_load_clip("sound/animal_talk/backing.wav");
    if (SoundPlayer_clip_frames(game.backing) < BAR_FRAMES)
    {
        fprintf(stderr, "Animal Talk requires at least one bar of backing audio\n");
        return;
    }
    for (int i = 0; i <= PLAYER_COUNT; ++i)
    {
        game.sounds[i] = SoundPlayer_load_clip(note_paths[i]);
        int required_frames = i == TICK_SAMPLE ? TICK_FRAMES : BEAT_FRAMES;
        if (SoundPlayer_clip_frames(game.sounds[i]) < (uint64_t)required_frames)
        {
            fprintf(stderr, "Animal Talk sample is missing or too short: %s\n", note_paths[i]);
            return;
        }
    }
    game.ready = 1;
}

static void AnimalTalk_construct(void)
{
    BasicSource_construct(&animal_talk_source);
    animal_talk_source.init = AnimalTalk_init;
    animal_talk_source.update = AnimalTalk_update;
    animal_talk_source.destruct = AnimalTalk_destruct;
}

BasicSource animal_talk_source = { .construct = AnimalTalk_construct };
