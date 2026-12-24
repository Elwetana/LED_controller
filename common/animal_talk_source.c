#define _CRT_SECURE_NO_WARNINGS

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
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
#include "animal_talk_lesson.h"
#include "animal_talk_rounds.h"
#include "animal_talk_progress.h"
#include "animal_talk_vocabulary.h"
#include "colours.h"
#include "sound_player.h"
#ifdef ANIMAL_TALK_TEST
#include "animal_talk_test.h"
#endif

enum
{
    MAX_COUNT_IN_TICKS = ANIMAL_TALK_MAX_BEATS_PER_BAR * ANIMAL_TALK_MAX_TICKS_PER_BEAT,
    MAX_EFFECT_CUES = (int)ANIMAL_TALK_MAX_SIGNS > MAX_COUNT_IN_TICKS ? ANIMAL_TALK_MAX_SIGNS : MAX_COUNT_IN_TICKS,
    FEEDBACK_DELAY_MS = 500,
    RETRY_TOLERANCE_DIVISOR = 40, /* A 2.5% increase. */
    PLAYER_COUNT = ANIMAL_TALK_MAX_PLAYERS,
    TICK_FRAMES = SOUND_PLAYER_SAMPLE_RATE * 35 / 1000,
    SCHEDULED_BUFFER_MS = 160,
    MAX_EXTRA_TAP_DETAILS = 64,
    TIMELINE_ENTRY_SIZE = 96,
    TOKEN_LENGTH = 32,
    ACTION_ID_LENGTH = 16,
    ACTION_REQUEST_SIZE = 24 + TOKEN_LENGTH + ACTION_ID_LENGTH + 8,
    RECENT_ACTION_COUNT = 256,
    ACTION_REPLY_SIZE = 768,
    CALIBRATION_MS = 5000,
    PALETTE_ENTRY_SIZE = 2 * ANIMAL_TALK_COLOUR_NAME_SIZE + 40,
    REPLY_SIZE = 320 + PALETTE_ENTRY_SIZE * 2 * ANIMAL_TALK_MAX_COLOURS
};

enum RoundPhase
{
    LOBBY, INTRO, LESSON, DEMONSTRATION, READY, COUNT_IN, RESPONSE, FEEDBACK, REWARD, RESULT,
    SHOWING, REVEAL, WORD_PREVIEW, CALIBRATION
};

static const char* const phase_names[] =
{
    "lobby", "intro", "lesson", "demo", "ready", "count_in", "response", "feedback", "reward", "result",
    "showing", "reveal", "word_preview", "calibration"
};

enum RoundCompatibility
{
    ROUND_UNCHECKED, ROUND_COMPATIBLE, ROUND_INCOMPATIBLE
};

struct AnimalTalkPlayer
{
    char token[TOKEN_LENGTH + 1];
    int clue_index;
};

struct AnimalTalkPerformanceTap
{
    int64_t frame;
    struct AnimalTalkAssignedNote assignment;
};

static struct
{
    void* context;
    void* reply;
    void* updates;
    int ready;
    int owns_audio;
    struct AnimalTalkPlayer players[PLAYER_COUNT];
    enum RoundPhase phase;
    struct AnimalTalkRound round;
    struct AnimalTalkLesson lesson;
    int pitch_numbers[ANIMAL_TALK_MAX_PITCHES];
    SoundClip* backing;
    SoundClip* vocal;
    SoundClip* pitches[ANIMAL_TALK_MAX_PITCHES];
    SoundClip* tick;
    struct AnimalTalkRounds rounds;
    SoundClip* backings[ANIMAL_TALK_MAX_ROUNDS];
    SoundClip* vocals[ANIMAL_TALK_MAX_ROUNDS];
    enum RoundCompatibility round_compatibility[PLAYER_COUNT + 1][ANIMAL_TALK_MAX_ROUNDS];
    int active_round;
    int tried_rounds[ANIMAL_TALK_MAX_ROUNDS];
    struct AnimalTalkVocabulary vocabulary;
    SoundClip* glosses[ANIMAL_TALK_MAX_WORDS];
    SoundClip* pronunciations[ANIMAL_TALK_MAX_WORDS];
    struct AnimalTalkProgress progress;
    const char* progress_path;
    const char* vocabulary_path;
    int progress_error;
    uint64_t state_revision;
    uint64_t vocabulary_revision;
    SoundClip* success_sound;
    SoundClip* failure_sound;
    SoundClip* reveal_announcement;
    SoundClip* intro_sound;
    uint64_t random;
    const struct AnimalTalkClue* showing_clue;
    int clue_position;
    struct
    {
        uint64_t start;
        uint64_t end;
    } clue_times[ANIMAL_TALK_MAX_SIGNS];
    int sign_word;
    uint64_t sign_start;
    uint64_t sign_end;
    uint64_t reveal_wave_start;
    uint64_t reveal_fade_start;
    char vocabulary_reply[64 + (256 + 2 * ANIMAL_TALK_COLOUR_NAME_SIZE) * ANIMAL_TALK_MAX_WORDS];
    struct SoundPlayerCue backing_cue;
    struct SoundPlayerCue cues[MAX_EFFECT_CUES];
    uint64_t backing_start;
    uint64_t section_end;
    uint64_t feedback_end;
    int response_success;
    int super_tap;
    uint64_t round_id;
    int matched[ANIMAL_TALK_MAX_NOTES];
    int timing_ms[ANIMAL_TALK_MAX_NOTES];
    unsigned int extra;
    struct
    {
        struct AnimalTalkPad pad;
        int offset_ms;
    } extra_taps[MAX_EXTRA_TAP_DETAILS];
    char report[256 + 16 * ANIMAL_TALK_MAX_NOTES +
                (72 + ANIMAL_TALK_PITCH_NAME_SIZE) * MAX_EXTRA_TAP_DETAILS];
    struct AnimalTalkPerformanceTap* played;
    size_t played_count;
    size_t played_capacity;
    int timeline_incomplete;
    char* timeline_report;
    size_t timeline_report_capacity;
    uint64_t calibration_end;
    ws2811_led_t calibration_first;
    ws2811_led_t calibration_second;
    ws2811_led_t shown_first;
    ws2811_led_t shown_second;
    int players_changed;
    struct
    {
        enum RoundPhase phase;
        uint64_t vocabulary_revision;
        unsigned int demo_tag;
        int ready;
    } published;
    struct
    {
        char request[ACTION_REQUEST_SIZE];
        char reply[ACTION_REPLY_SIZE];
    } recent_actions[RECENT_ACTION_COUNT];
    unsigned int next_action;
} game;

static int learned_count(void)
{
    int count = 0;
    for (int i = 0; i < game.vocabulary.word_count; ++i)
        count += game.vocabulary.words[i].learned;
    return count;
}

static int save_progress(struct AnimalTalkProgress progress)
{
    int saved = AnimalTalk_write_progress(game.progress_path, game.vocabulary_path, &game.vocabulary, progress);
    if (!saved && !game.progress_error)
        fprintf(stderr, "Animal Talk could not save %s\n", game.progress_path);
    game.progress_error = !saved;
    return saved;
}

static void record_activity(int changed)
{
    time_t now = time(NULL);
    if (now == (time_t)-1)
        return;
    time_t expires = now + ANIMAL_TALK_PROGRESS_SECONDS;
    if (changed || expires != game.progress.expires)
    {
        game.progress.expires = expires;
        if (game.progress.intro_played || game.progress.completed_rounds[0] || learned_count())
            save_progress(game.progress);
    }
}

static int find_player_slot(const char* token)
{
    for (int i = 0; i < PLAYER_COUNT; ++i)
        if (!strcmp(game.players[i].token, token))
            return i;
    return -1;
}

static int first_empty_player_slot(void)
{
    for (int i = 0; i < PLAYER_COUNT; ++i)
        if (!game.players[i].token[0])
            return i;
    return -1;
}

static int joined_players(void)
{
    int count = 0;
    for (int i = 0; i < PLAYER_COUNT; ++i)
        count += game.players[i].token[0] != '\0';
    return count;
}

static unsigned int rhythm_rgb(int colour)
{
    return game.vocabulary.rhythm.colours[colour].rgb;
}

static int lesson_player_count(const struct AnimalTalkRound* round, int joined)
{
    return joined < round->note_count ? joined : round->note_count;
}

static int round_is_compatible(int players, int round)
{
    enum RoundCompatibility* compatibility = &game.round_compatibility[players][round];
    if (*compatibility == ROUND_UNCHECKED)
    {
        struct AnimalTalkLesson candidate;
        const struct AnimalTalkRound* entry = &game.rounds.entries[round];
        *compatibility = AnimalTalk_assign_pads(entry, lesson_player_count(entry, players), game.vocabulary.rhythm.count,
                                              &candidate) ? ROUND_COMPATIBLE : ROUND_INCOMPATIBLE;
    }
    return *compatibility == ROUND_COMPATIBLE;
}

static int next_round_for_players(int players)
{
    if (players < 2)
        return -1;

    int best = -1;
    int best_completed = 1;
    for (int i = 0; i < game.rounds.count; ++i)
    {
        const struct AnimalTalkRound* round = &game.rounds.entries[i];
        int completed = AnimalTalk_round_completed(&game.progress, round->number);
        if (best >= 0 && (completed > best_completed ||
                         (completed == best_completed && round->difficulty >= game.rounds.entries[best].difficulty)))
            continue;
        if (!round_is_compatible(players, i))
            continue;
        best = i;
        best_completed = completed;
    }
    return best;
}

static int different_round_for_players(int players)
{
    if (players < 2)
        return -1;

    /* Start with unseen alternatives, in ascending difficulty and then file order. */
    int best = -1;
    for (int i = 0; i < game.rounds.count; ++i)
    {
        if (i == game.active_round)
            continue;
        if (best >= 0 && (game.tried_rounds[i] > game.tried_rounds[best] ||
                         (game.tried_rounds[i] == game.tried_rounds[best] &&
                          game.rounds.entries[i].difficulty >= game.rounds.entries[best].difficulty)))
            continue;
        if (round_is_compatible(players, i))
            best = i;
    }
    return best;
}

static int waiting_for_lesson(void)
{
    return game.phase == LESSON || game.phase == READY || game.phase == RESULT;
}

static int in_lesson(int player)
{
    return game.lesson.players[player].count > 0 && !(game.phase == FEEDBACK && game.response_success);
}

/* Tags identify the sounding player's pad. Zero is reserved for untagged effects. */
static unsigned int note_tag(int player, int pad)
{
    return (unsigned int)(player * ANIMAL_TALK_PADS_PER_PLAYER + pad + 1);
}

static unsigned int demo_tag(void)
{
    return game.phase == DEMONSTRATION && SoundPlayer_audible_frame() >= game.backing_start ?
           SoundPlayer_audible_tag() : 0;
}

static void show_state(char* response, size_t size, int player)
{
    int players = joined_players();
    int part_of_lesson = in_lesson(player);
    int active_pad = -1;
    char pads_json[2 + ANIMAL_TALK_PADS_PER_PLAYER * (ANIMAL_TALK_PITCH_NAME_SIZE + 56)] = "";
    if (part_of_lesson)
    {
        const struct AnimalTalkPads* pads = &game.lesson.players[player];
        unsigned int audible_tag = demo_tag();
        int length = 0;
        for (int i = 0; i < pads->count; ++i)
        {
            const struct AnimalTalkPad* pad = &pads->entries[i];
            if (audible_tag == note_tag(player, i))
                active_pad = i;
            length += snprintf(pads_json + length, sizeof(pads_json) - length,
                               "%s{\"note\":\"%s\",\"number\":%d,\"colour\":\"#%06x\"}",
                               i ? "," : "", game.rounds.pitches[pad->pitch].name,
                               game.pitch_numbers[pad->pitch], rhythm_rgb(pad->colour));
        }
    }

    snprintf(response, size,
             "{\"result\":\"ok\",\"revision\":\"%llu\",\"pads\":[%s],\"active_pad\":%d,\"phase\":\"%s\","
             "\"players\":%d,\"player\":%d,\"part_of_lesson\":%s,\"round_id\":\"%llu\","
             "\"learned\":%d,\"vocabulary_revision\":\"%llu\",\"vocabulary_total\":%d,"
             "\"can_teach\":%s,\"can_change_lesson\":%s,\"can_show\":%s,\"has_intro\":%s}",
             (unsigned long long)++game.state_revision, pads_json, active_pad, phase_names[game.phase],
             players, player,
             part_of_lesson ? "true" : "false",
             (unsigned long long)game.round_id, learned_count(),
             (unsigned long long)game.vocabulary_revision, game.vocabulary.teachable_count,
             game.phase == LOBBY && next_round_for_players(players) >= 0 ? "true" : "false",
             waiting_for_lesson() && different_round_for_players(players) >= 0 ? "true" : "false",
             game.players[player].clue_index >= 0 ? "true" : "false",
             game.intro_sound ? "true" : "false");
}

static void publish_player(const char* token, int player)
{
    char state[ACTION_REPLY_SIZE];
    const char* message = "{\"result\":\"join_required\"}";
    if (!game.ready)
        message = "{\"result\":\"audio_unavailable\"}";
    else if (player >= 0)
    {
        show_state(state, sizeof(state), player);
        message = state;
    }

    if (zmq_send(game.updates, token, TOKEN_LENGTH, ZMQ_SNDMORE | ZMQ_DONTWAIT) >= 0)
        zmq_send(game.updates, message, strlen(message), ZMQ_DONTWAIT);
}

static void publish_updates(void)
{
    if (!game.updates)
        return;

    /* XPUB lets the controller send a fresh snapshot as soon as a phone subscribes. */
    for (int i = 0; i < PLAYER_COUNT; ++i)
    {
        char subscription[TOKEN_LENGTH + 2];
        int size = zmq_recv(game.updates, subscription, sizeof(subscription) - 1, ZMQ_DONTWAIT);
        if (size < 0)
            break;
        if (size == TOKEN_LENGTH + 1 && subscription[0] == 1)
        {
            subscription[size] = '\0';
            const char* token = subscription + 1;
            if (strspn(token, "0123456789abcdef") == TOKEN_LENGTH)
                publish_player(token, find_player_slot(token));
        }
    }

    unsigned int tag = demo_tag();
    if (!game.players_changed && game.phase == game.published.phase &&
        game.vocabulary_revision == game.published.vocabulary_revision &&
        tag == game.published.demo_tag && game.ready == game.published.ready)
        return;

    game.players_changed = 0;
    game.published.phase = game.phase;
    game.published.vocabulary_revision = game.vocabulary_revision;
    game.published.demo_tag = tag;
    game.published.ready = game.ready;
    for (int i = 0; i < PLAYER_COUNT; ++i)
        if (game.players[i].token[0])
            publish_player(game.players[i].token, i);
}

static void schedule_section(int cue_count, uint64_t backing_start, uint64_t backing_end,
                             uint64_t backing_offset, int backing_gain_percent)
{
    game.backing_cue = (struct SoundPlayerCue){
        game.backing, backing_start, backing_end, 0, backing_offset, 0, backing_gain_percent
    };
    SoundPlayer_schedule(SOUND_BACKING, &game.backing_cue, backing_end > backing_start ? 1 : 0);
    SoundPlayer_schedule(SOUND_EFFECT, game.cues, cue_count);
    SoundPlayer_buffer_through(0);
}

static uint64_t display_frames(int ms)
{
    return ((uint64_t)ms * SOUND_PLAYER_SAMPLE_RATE + 500) / 1000;
}

static int trigger_note(int pitch, unsigned int tag, uint64_t start, uint64_t end)
{
    uint64_t gap = display_frames(game.vocabulary.note_gap_ms);
    uint64_t max_gap = (end - start) / 4;
    uint64_t tag_end = end - (gap < max_gap ? gap : max_gap);
    struct SoundPlayerCue note = {game.pitches[pitch], start, end, 0, 0, tag, 100};
    if (SoundPlayer_queue_note(note, &game.rounds.envelope, tag_end))
        return 1;
    fprintf(stderr, "Animal Talk could not schedule %s in %s at audio frame %llu\n",
            game.rounds.pitches[pitch].name, phase_names[game.phase], (unsigned long long)start);
    return 0;
}

static int random_below(int count)
{
    uint64_t options = (uint64_t)count;
    uint64_t limit = UINT64_MAX - UINT64_MAX % options;
    uint64_t random;
    /* Use separate state because the other games use deliberately seeded rand(). */
    do
    {
        game.random ^= game.random >> 12;
        game.random ^= game.random << 25;
        game.random ^= game.random >> 27;
        random = game.random * UINT64_C(2685821657736338717) - 1;
    } while (random >= limit);

    return (int)(random % options);
}

static void shuffle(int* items, int count)
{
    for (int i = count - 1; i > 0; --i)
    {
        int j = random_below(i + 1);
        int item = items[j];
        items[j] = items[i];
        items[i] = item;
    }
}

static int draw_word(void)
{
    int options = game.vocabulary.teachable_count - learned_count();
    if (!options)
        return -1;
    int remaining = random_below(options);
    for (int i = 0; i < game.vocabulary.word_count; ++i)
    {
        if (!game.vocabulary.words[i].teachable || game.vocabulary.words[i].learned)
            continue;
        if (remaining == 0)
            return i;
        --remaining;
    }
    return -1;
}

static uint64_t add_effect(int cue, SoundClip* clip, uint64_t start)
{
    game.cues[cue] = (struct SoundPlayerCue){clip, start, 0, 0, 0, 0, 100};
    return start + SoundPlayer_clip_frames(clip);
}

static void start_show(const struct AnimalTalkClue* clue)
{
    uint64_t minimum_duration = display_frames(game.vocabulary.sign_ms);
    uint64_t end = SoundPlayer_next_frame();
    int cue_count = 0;
    // Schedule the whole clue before any of its audio reaches the output queue.
    for (int i = 0; i < clue->sign_count; ++i)
    {
        const struct AnimalTalkClueSign* sign = &clue->signs[i];
        uint64_t start = end;
        if (i)
            start += display_frames(sign->part_start ? game.vocabulary.part_gap_ms : game.vocabulary.word_gap_ms);
        SoundClip* pronunciation = sign->sign < ANIMAL_TALK_MAX_WORDS ? game.pronunciations[sign->sign] : NULL;
        uint64_t speech_end = pronunciation ? add_effect(cue_count++, pronunciation, start) : start;
        end = start + minimum_duration;
        if (speech_end > end)
            end = speech_end;
        game.clue_times[i].start = start;
        game.clue_times[i].end = end;
#ifdef ANIMAL_TALK_TEST
        AnimalTalkTest_trace("clue_sign", "\"index\":%d,\"sign\":%d,\"start\":%llu,\"speech_end\":%llu,\"end\":%llu",
                             i, sign->sign, (unsigned long long)start, (unsigned long long)speech_end,
                             (unsigned long long)end);
#endif
    }
    schedule_section(cue_count, 0, 0, 0, 100);
    if (cue_count)
        SoundPlayer_buffer_through(end);
    game.phase = SHOWING;
    game.showing_clue = clue;
    game.clue_position = 0;
}

static void start_intro(void)
{
    schedule_section(0, 0, 0, 0, 100);
    uint64_t start = SoundPlayer_next_frame();
    game.section_end = add_effect(0, game.intro_sound, start);
    SoundPlayer_schedule(SOUND_EFFECT, game.cues, 1);
    game.phase = INTRO;
    game.progress.intro_played = 1;
    record_activity(1);
}

static void learn_word(int word)
{
    if (game.vocabulary.words[word].learned)
        return;
    game.vocabulary.words[word].learned = 1;
    ++game.vocabulary_revision;
    record_activity(1);
#ifdef ANIMAL_TALK_TEST
    AnimalTalkTest_trace("word_learned", "\"word\":%d,\"audible\":%llu", word,
                         (unsigned long long)SoundPlayer_audible_frame());
#endif
}

static void start_reveal(uint64_t after_frame)
{
    int word = draw_word();
    if (word < 0)
        return;

    game.sign_word = word;
    game.phase = REVEAL;
    schedule_section(0, 0, 0, 0, 100);

    const struct AnimalTalkReveal* reveal = &game.vocabulary.reveal;
    uint64_t announcement_start = after_frame + display_frames(reveal->announcement_wait_ms);
    uint64_t submitted = SoundPlayer_next_frame();
    if (announcement_start < submitted)
        announcement_start = submitted;

    uint64_t announcement_end = announcement_start;
    int cue_count = 0;
    if (game.reveal_announcement)
        announcement_end = add_effect(cue_count++, game.reveal_announcement, announcement_start);
    game.sign_start = announcement_end + display_frames(reveal->sign_wait_ms);
    SoundClip* pronunciation = game.pronunciations[word];
    uint64_t gloss_start = pronunciation ? add_effect(cue_count++, pronunciation, game.sign_start) : game.sign_start;
    game.reveal_wave_start = add_effect(cue_count++, game.glosses[word], gloss_start);
    game.reveal_fade_start = game.reveal_wave_start + display_frames(reveal->wave_ms);
    game.sign_end = game.reveal_fade_start + display_frames(reveal->fade_ms);
    SoundPlayer_schedule(SOUND_EFFECT, game.cues, cue_count);
    if (pronunciation)
        SoundPlayer_buffer_through(game.reveal_wave_start);
    record_activity(0);
#ifdef ANIMAL_TALK_TEST
    AnimalTalkTest_trace("word_reveal", "\"after\":%llu,\"announcement\":%llu,\"announcement_end\":%llu,"
                         "\"word\":%d,\"sign\":%llu,\"gloss\":%llu,\"wave\":%llu,\"fade\":%llu,\"end\":%llu",
                         (unsigned long long)after_frame, (unsigned long long)announcement_start,
                         (unsigned long long)announcement_end, word, (unsigned long long)game.sign_start,
                         (unsigned long long)gloss_start,
                         (unsigned long long)game.reveal_wave_start, (unsigned long long)game.reveal_fade_start,
                         (unsigned long long)game.sign_end);
#endif
}

static const char* show_learned_word(const char* name)
{
    if (game.phase != LOBBY)
        return "{\"result\":\"busy\"}";

    int word = AnimalTalk_find_word(&game.vocabulary, name);
    if (word < 0 || !game.vocabulary.words[word].learned)
        return "{\"result\":\"word_not_learned\"}";

    schedule_section(0, 0, 0, 0, 100);
    game.sign_word = word;
    game.sign_start = SoundPlayer_next_frame();
    game.sign_end = game.sign_start + display_frames(game.vocabulary.sign_ms);
    game.phase = WORD_PREVIEW;
    return NULL;
}

static int displayed_sign(uint64_t audible)
{
    if (game.phase == REVEAL)
    {
        if (audible < game.sign_start)
            return -1;

        if (audible >= game.reveal_wave_start)
            learn_word(game.sign_word);
        if (audible >= game.sign_end)
            game.phase = LOBBY;
        else
            return game.sign_word;
    }
    else if (game.phase == WORD_PREVIEW)
    {
        if (audible >= game.sign_end)
            game.phase = LOBBY;
        else if (audible >= game.sign_start)
            return game.sign_word;
    }
    else if (game.phase == SHOWING)
    {
        while (audible >= game.clue_times[game.clue_position].end)
        {
            if (++game.clue_position == game.showing_clue->sign_count)
            {
                game.phase = LOBBY;
                return -1;
            }
        }
        if (audible >= game.clue_times[game.clue_position].start)
            return game.showing_clue->signs[game.clue_position].sign;
    }
    return -1;
}

static void draw_reveal_animation(ws2811_led_t* leds, int count, ws2811_led_t first, ws2811_led_t second,
                                  uint64_t audible)
{
    const double cycle = 6.283185307179586;
    uint64_t wave_frame = audible < game.reveal_fade_start ? audible : game.reveal_fade_start;
    double seconds = (double)(wave_frame - game.reveal_wave_start) / SOUND_PLAYER_SAMPLE_RATE;
    double wave_strength = fmin(1.0, seconds * 4.0);
    double fade = 1.0;
    if (audible > game.reveal_fade_start)
        fade = (double)(game.sign_end - audible) / (game.sign_end - game.reveal_fade_start);

    int block = game.vocabulary.block_length;
    for (int i = 0; i < count; ++i)
    {
        double position = (double)i / count;
        // Two and three crests travel at different speeds along the chain.
        double first_wave = cos(cycle * (2.0 * position - 0.75 * seconds));
        double second_wave = cos(cycle * (3.0 * position - 1.35 * seconds));
        double brightness = 1.0 - wave_strength * (0.23 - 0.14 * first_wave - 0.09 * second_wave);
        ws2811_led_t colour = (i / block) % 2 == 0 ? first : second;
        leds[i] = multiply_rgb_color(colour, brightness * fade);
    }
#ifdef ANIMAL_TALK_TEST
    if (count > 0)
        AnimalTalkTest_trace("word_reveal_led", "\"audible\":%llu,\"first\":%u,\"next_block\":%u,\"last\":%u",
                             (unsigned long long)audible, (unsigned int)leds[0],
                             (unsigned int)leds[block < count ? block : 0], (unsigned int)leds[count - 1]);
#endif
}

static unsigned int language_swatch_rgb(ws2811_led_t rgb)
{
    hsl_t colour;
    rgb2hsl(rgb, &colour);
    if (colour.l >= 0.5f)
        return rgb;
    colour.l = 0.5f;
    return hsl2rgb(&colour);
}

static const char* vocabulary_reply(void)
{
    size_t size = sizeof(game.vocabulary_reply);
    char* reply = game.vocabulary_reply;
    int length = snprintf(reply, size, "{\"result\":\"ok\",\"vocabulary_revision\":\"%llu\",\"words\":[",
                          (unsigned long long)game.vocabulary_revision);
    for (int i = 0; i < game.vocabulary.word_count; ++i)
    {
        const struct AnimalTalkWord* word = &game.vocabulary.words[i];
        if (!word->learned)
            continue;
        const struct AnimalTalkColour* first = &game.vocabulary.language.colours[word->colours[0]];
        const struct AnimalTalkColour* second = &game.vocabulary.language.colours[word->colours[1]];
        int written = snprintf(reply + length, size - length,
                               "{\"id\":\"%s\",\"gloss\":\"%s\",\"colours\":["
                               "{\"name\":\"%s\",\"rgb\":\"#%06x\",\"display_rgb\":\"#%06x\"},"
                               "{\"name\":\"%s\",\"rgb\":\"#%06x\",\"display_rgb\":\"#%06x\"}]},",
                               word->name, word->gloss, first->name, (unsigned int)first->rgb,
                               language_swatch_rgb(first->rgb), second->name, (unsigned int)second->rgb,
                               language_swatch_rgb(second->rgb));
        if (written < 0 || (size_t)written >= size - length - 2)
            return "{\"result\":\"invalid\"}";
        length += written;
    }
    if (learned_count())
        --length;
    strcpy(reply + length, "]}");
    return reply;
}

static int prepare_count_in(void)
{
    uint64_t count_in_start = SoundPlayer_next_frame();
    uint64_t notes_end = SoundPlayer_notes_end();
    if (count_in_start < notes_end)
        count_in_start = notes_end;

    int ticks_per_beat = game.round.ticks_per_beat;
    int tick_count = game.round.beats_per_bar * ticks_per_beat;
    uint64_t shortest_spacing = game.round.beat_frames / ticks_per_beat;
    uint64_t tick_frames = shortest_spacing < TICK_FRAMES ? shortest_spacing : TICK_FRAMES;
    for (int i = 0; i < tick_count; ++i)
    {
        // Round each tick relative to the start so the main beats stay on their original frames.
        uint64_t offset = (i * game.round.beat_frames + ticks_per_beat / 2) / ticks_per_beat;
        uint64_t start = count_in_start + offset;
        int gain = i % ticks_per_beat == 0 ? 100 : 50;
        game.cues[i] = (struct SoundPlayerCue){game.tick, start, start + tick_frames, 0, 0, 0, gain};
    }
    game.backing_start = count_in_start + game.round.beats_per_bar * game.round.beat_frames;
    game.section_end = game.backing_start + (game.round.end_frame - game.round.start_frame);
#ifdef ANIMAL_TALK_TEST
    AnimalTalkTest_trace("count_in", "\"start\":%llu,\"backing_start\":%llu,\"beat_frames\":%llu,"
                         "\"tick_frames\":%llu,\"ticks\":%d,\"ticks_per_beat\":%d,\"round\":%d",
                         (unsigned long long)count_in_start, (unsigned long long)game.backing_start,
                         (unsigned long long)game.round.beat_frames, (unsigned long long)tick_frames,
                         tick_count, ticks_per_beat, game.round.number);
#endif
    return tick_count;
}

#ifdef ANIMAL_TALK_TEST
static struct
{
    const char* phase;
    uint64_t frame;
} test_first_tap;
#endif

static int start_demo(void)
{
    int tick_count = prepare_count_in();
    for (int i = 0; i < game.round.note_count; ++i)
    {
        const struct AnimalTalkNote* note = &game.round.notes[i];
        struct AnimalTalkAssignedNote assigned = game.lesson.notes[i];
        uint64_t start = game.backing_start + note->offset_frames;
        if (!trigger_note(note->pitch, note_tag(assigned.player, assigned.pad), start, start + note->duration_frames))
        {
            SoundPlayer_clear_notes();
            return 0;
        }
    }
    schedule_section(tick_count, game.backing_start, game.section_end, game.round.start_frame, 100);
    SoundPlayer_buffer_through(game.section_end);
    game.phase = DEMONSTRATION;
    return 1;
}

static void clear_attempt_report(void)
{
    game.report[0] = '\0';
    if (game.timeline_report)
        game.timeline_report[0] = '\0';
}

static void reset_attempt(void)
{
    clear_attempt_report();
    game.played_count = 0;
    game.timeline_incomplete = 0;
#ifdef ANIMAL_TALK_TEST
    test_first_tap.phase = NULL;
    test_first_tap.frame = 0;
#endif
    memset(game.matched, 0, sizeof(game.matched));
    game.extra = 0;
    game.super_tap = 0;
}

static void start_response(void)
{
    int tick_count = prepare_count_in();
    game.round_id = animal_talk_source.current_time;
    reset_attempt();
    schedule_section(tick_count, game.backing_start, game.section_end, game.round.start_frame, 100);
    // Drop back to the interactive buffer before the first eligible tap.
    uint64_t first_note = game.backing_start + game.round.notes[0].offset_frames;
    uint64_t first_eligible = first_note > game.round.tolerance_frames ? first_note - game.round.tolerance_frames : 0;
    SoundPlayer_buffer_through(first_eligible < game.backing_start ? first_eligible : game.backing_start);
    game.phase = COUNT_IN;
}


static void start_feedback(int success)
{
    uint64_t start = game.section_end + display_frames(FEEDBACK_DELAY_MS);
    uint64_t notes_end = SoundPlayer_notes_end();
    if (start < notes_end)
        start = notes_end;
    uint64_t next = SoundPlayer_next_frame();
    if (start < next)
        start = next;

    game.response_success = success;
    game.feedback_end = add_effect(0, success ? game.success_sound : game.failure_sound, start);
    if (success)
    {
        uint64_t reward_start = game.feedback_end;
        uint64_t reward_offset = game.round.reward_start_frame;
        game.section_end = reward_start + (game.round.reward_end_frame - reward_offset);
        game.cues[1] = (struct SoundPlayerCue){
            game.vocal, reward_start, game.section_end, 0, reward_offset, 0, game.round.reward_vocal_gain_percent
        };
        schedule_section(2, reward_start, game.section_end, reward_offset, game.round.reward_backing_gain_percent);
#ifdef ANIMAL_TALK_TEST
        AnimalTalkTest_trace("reward_audio", "\"round\":%d,\"start\":%llu,\"end\":%llu", game.round.number,
                             (unsigned long long)reward_start, (unsigned long long)game.section_end);
#endif
    }
    else
        schedule_section(1, 0, 0, 0, 100);

    int completed = success && AnimalTalk_complete_round(&game.progress, game.round.number);
    record_activity(completed);
    game.phase = FEEDBACK;
}

static void record_performance_tap(int player, int pad, int64_t frame)
{
    if (game.timeline_incomplete)
        return;

    if (game.played_count == game.played_capacity)
    {
        size_t limit = SIZE_MAX / sizeof(*game.played);
        size_t capacity = game.played_capacity ? game.played_capacity * 2 : 32;
        if (game.played_capacity > limit / 2)
            capacity = limit;
        struct AnimalTalkPerformanceTap* played =
            capacity > game.played_capacity ? realloc(game.played, capacity * sizeof(*played)) : NULL;
        if (!played)
        {
            game.timeline_incomplete = 1;
            fprintf(stderr, "Animal Talk could not record the complete performance timeline\n");
            return;
        }
        game.played = played;
        game.played_capacity = capacity;
    }

    game.played[game.played_count++] = (struct AnimalTalkPerformanceTap){frame, {player, pad}};
}

static const struct AnimalTalkPad* assigned_pad(struct AnimalTalkAssignedNote assignment)
{
    return &game.lesson.players[assignment.player].entries[assignment.pad];
}

static int format_timeline_event(char* text, size_t size, const struct AnimalTalkPerformanceTap* event,
                                 size_t index, const char* extra_fields)
{
    int player = event->assignment.player;
    const struct AnimalTalkPad* pad = assigned_pad(event->assignment);
    return snprintf(text, size,
                    "%s{\"frame\":%lld,\"number\":%d,\"colour\":\"#%06x\",\"player\":%d%s}",
                    index ? "," : "", (long long)event->frame, game.pitch_numbers[pad->pitch],
                    rhythm_rgb(pad->colour), player, extra_fields);
}

static int build_timeline_report(void)
{
    if (game.timeline_incomplete)
        return 0;

    size_t score_length = strlen(game.report) - 1;    // Replace the report's final brace with the timeline.
    size_t fixed_size = score_length + 128 + (size_t)game.round.note_count * TIMELINE_ENTRY_SIZE;
    if (game.played_count > (SIZE_MAX - fixed_size) / TIMELINE_ENTRY_SIZE)
        return 0;
    size_t size = fixed_size + game.played_count * TIMELINE_ENTRY_SIZE;
    if (size > game.timeline_report_capacity)
    {
        char* report = realloc(game.timeline_report, size);
        if (!report)
            return 0;
        game.timeline_report = report;
        game.timeline_report_capacity = size;
    }

    char* report = game.timeline_report;
    memcpy(report, game.report, score_length);
    size_t length = score_length + snprintf(report + score_length, size - score_length,
                                            ",\"timeline\":{\"beat_frames\":%llu,\"phrase_frames\":%llu,\"expected\":[",
                                            (unsigned long long)game.round.beat_frames,
                                            (unsigned long long)(game.round.end_frame - game.round.start_frame));
    for (int i = 0; i < game.round.note_count; ++i)
    {
        struct AnimalTalkPerformanceTap event = {(int64_t)game.round.notes[i].offset_frames, game.lesson.notes[i]};
        length += format_timeline_event(report + length, size - length, &event, i,
                                        game.matched[i] ? ",\"matched\":true" : ",\"matched\":false");
    }
    length += snprintf(report + length, size - length, "],\"played\":[");
    for (size_t i = 0; i < game.played_count; ++i)
        length += format_timeline_event(report + length, size - length, &game.played[i], i, "");
    strcpy(report + length, "]}}");
    return 1;
}

static int sequence_matches(void)
{
    if (game.timeline_incomplete || game.played_count != (size_t)game.round.note_count)
        return 0;

    for (size_t i = 0; i < game.played_count; ++i)
    {
        const struct AnimalTalkPad* expected = assigned_pad(game.lesson.notes[i]);
        const struct AnimalTalkPad* played = assigned_pad(game.played[i].assignment);
        if (played->pitch != expected->pitch || played->colour != expected->colour)
            return 0;
    }
    return 1;
}

static void finish_response(void)
{
    int expected = game.round.note_count;
    int matches = 0;
    char timings[ANIMAL_TALK_MAX_NOTES][16];
    for (int i = 0; i < expected; ++i)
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
                          "{\"result\":\"complete\",\"round_id\":\"%llu\",\"config_round\":%d,\"tolerance_ms\":%llu,\"score\":"
                          "{\"matched\":%d,\"expected\":%d,\"missed\":%d,\"extra\":%u,\"timing_ms\":[",
                          (unsigned long long)game.round_id, game.round.number,
                          (unsigned long long)((game.round.tolerance_frames * 1000 + SOUND_PLAYER_SAMPLE_RATE / 2) /
                                               SOUND_PLAYER_SAMPLE_RATE), matches, expected,
                          expected - matches, game.extra);
    for (int i = 0; i < expected; ++i)
        length += snprintf(game.report + length, sizeof(game.report) - length,
                           "%s%s", i ? "," : "", timings[i]);
    length += snprintf(game.report + length, sizeof(game.report) - length, "],\"extra_taps\":[");
    unsigned int recorded = game.extra < MAX_EXTRA_TAP_DETAILS ? game.extra : MAX_EXTRA_TAP_DETAILS;
    for (unsigned int i = 0; i < recorded; ++i)
    {
        const struct AnimalTalkPad* pad = &game.extra_taps[i].pad;
        length += snprintf(game.report + length, sizeof(game.report) - length,
                           "%s{\"note\":\"%s\",\"colour\":\"#%06x\",\"offset_ms\":%d}", i ? "," : "",
                           game.rounds.pitches[pad->pitch].name, rhythm_rgb(pad->colour),
                           game.extra_taps[i].offset_ms);
    }
    int success = game.super_tap || matches == expected || (matches * 4 >= expected * 3 && sequence_matches());
    snprintf(game.report + length, sizeof(game.report) - length,
             "],\"extra_taps_omitted\":%u,\"success\":%s,\"super_tap\":%s}}",
             game.extra - recorded, success ? "true" : "false", game.super_tap ? "true" : "false");
    if (!build_timeline_report())
    {
        if (!game.timeline_incomplete)
            fprintf(stderr, "Animal Talk could not format the performance timeline\n");
        size_t end = strlen(game.report) - 1;
        snprintf(game.report + end, sizeof(game.report) - end, ",\"timeline\":null}");
    }

    if (!success)
    {
        /* Any two positions in the excerpt already fit in a window this wide. */
        uint64_t excerpt_frames = game.round.end_frame - game.round.start_frame;
        uint64_t tolerance = game.round.tolerance_frames;
        if (tolerance < excerpt_frames)
        {
            uint64_t relaxed = tolerance + (tolerance + RETRY_TOLERANCE_DIVISOR / 2) / RETRY_TOLERANCE_DIVISOR;
            game.round.tolerance_frames = relaxed < excerpt_frames ? relaxed : excerpt_frames;
        }
    }

    start_feedback(success);
}

static const char* play_tap(int player, int pad, char* response, size_t size)
{
    int count_in = game.phase == COUNT_IN;
    int scoring = count_in || game.phase == RESPONSE;
    if (!in_lesson(player) || pad >= game.lesson.players[player].count ||
        (!scoring && !waiting_for_lesson()))
        return "{\"result\":\"ignored\"}";

    struct AnimalTalkPad assignment = game.lesson.players[player].entries[pad];
    int pitch = assignment.pitch;
    unsigned int tag = note_tag(player, pad);
    uint64_t start = SoundPlayer_next_frame();
    if (!scoring)
    {
        record_activity(0);
        return trigger_note(pitch, tag, start, start + game.round.beat_frames) ?
               "{\"result\":\"ok\",\"audio_scheduled\":true}" :
               "{\"result\":\"ok\",\"audio_scheduled\":false}";
    }

    int64_t frame = (int64_t)SoundPlayer_audible_frame() - (int64_t)game.backing_start;
    int64_t tolerance = (int64_t)game.round.tolerance_frames;
    if (count_in && frame < (int64_t)game.round.notes[0].offset_frames - tolerance)
        return "{\"result\":\"ignored\"}";

    int64_t best_delta = 0;
    int best = -1;
    int64_t nearest_distance = INT64_MAX;
    uint64_t duration = game.round.beat_frames;
    uint64_t clip_frames = SoundPlayer_clip_frames(game.pitches[pitch]);
    for (int i = 0; i < game.round.note_count; ++i)
    {
        const struct AnimalTalkNote* note = &game.round.notes[i];
        struct AnimalTalkAssignedNote assigned = game.lesson.notes[i];
        int64_t delta = frame - (int64_t)note->offset_frames;
        int64_t distance = llabs(delta);
        /* A wrong or repeated tap can borrow the nearest duration its sample can sustain. */
        if (distance < nearest_distance && note->duration_frames + game.rounds.envelope.release_frames <= clip_frames)
        {
            nearest_distance = distance;
            duration = note->duration_frames;
        }
        if (assigned.player == player && assigned.pad == pad && !game.matched[i] && distance <= tolerance &&
            (best < 0 || distance < llabs(best_delta)))
        {
            best = i;
            best_delta = delta;
        }
    }
    // Count-in taps score only if they match a note.
    if (count_in && best < 0)
        return "{\"result\":\"ignored\"}";

    record_performance_tap(player, pad, frame);
    record_activity(0);
    if (best >= 0)
        duration = game.round.notes[best].duration_frames;
    const char* audio_scheduled = trigger_note(pitch, tag, start, start + duration) ? "true" : "false";

    if (best >= 0)
    {
        game.matched[best] = 1;
        game.timing_ms[best] = (int)(best_delta * 1000 / SOUND_PLAYER_SAMPLE_RATE);
        snprintf(response, size,
                 "{\"result\":\"ok\",\"round_id\":\"%llu\",\"tap\":\"matched\","
                 "\"event\":%d,\"timing_ms\":%d,\"audio_scheduled\":%s}",
                 (unsigned long long)game.round_id, best + 1, game.timing_ms[best], audio_scheduled);
        return response;
    }

    int offset_ms = (int)(frame * 1000 / SOUND_PLAYER_SAMPLE_RATE);
    if (game.extra < MAX_EXTRA_TAP_DETAILS)
    {
        game.extra_taps[game.extra].pad = assignment;
        game.extra_taps[game.extra].offset_ms = offset_ms;
    }
    game.extra++;
    snprintf(response, size,
             "{\"result\":\"ok\",\"round_id\":\"%llu\",\"tap\":\"extra\",\"note\":\"%s\","
             "\"colour\":\"#%06x\",\"offset_ms\":%d,\"audio_scheduled\":%s}",
             (unsigned long long)game.round_id, game.rounds.pitches[pitch].name, rhythm_rgb(assignment.colour), offset_ms,
             audio_scheduled);
    return response;
}


static void end_lesson(void)
{
    clear_attempt_report();
    if (game.phase == COUNT_IN || game.phase == RESPONSE)
        snprintf(game.report, sizeof(game.report), "{\"result\":\"cancelled\",\"round_id\":\"%llu\"}",
                 (unsigned long long)game.round_id);
    else
        game.round_id = 0;
    schedule_section(0, 0, 0, 0, 100);
    SoundPlayer_clear_notes();
    game.lesson = (struct AnimalTalkLesson){0};
    game.super_tap = 0;
    game.phase = LOBBY;
}

static void reset_progress(void)
{
    end_lesson();
    game.progress = (struct AnimalTalkProgress){0};
    for (int i = 0; i < game.vocabulary.word_count; ++i)
        game.vocabulary.words[i].learned = 0;
    ++game.vocabulary_revision;
    memset(game.tried_rounds, 0, sizeof(game.tried_rounds));
}

static const char* admin_reply(char* response, size_t size)
{
    snprintf(response, size,
             "{\"result\":\"ok\",\"phase\":\"%s\",\"learned\":%d,\"vocabulary_total\":%d}",
             phase_names[game.phase], learned_count(), game.vocabulary.teachable_count);
    return response;
}

static int read_pitch_semitone(const char* note, int* semitone)
{
    const char letters[] = "CDEFGAB";
    const int natural[] = {0, 2, 4, 5, 7, 9, 11};
    if (!*note)
        return 0;
    const char* letter = strchr(letters, toupper((unsigned char)*note++));
    if (!letter)
        return 0;

    int step = natural[letter - letters];
    while (*note == '#' || *note == 'b' || *note == 'B')
        step += *note++ == '#' ? 1 : -1;

    char* end;
    errno = 0;
    long octave = strtol(note, &end, 10);
    if (end == note || *end || errno || octave < INT_MIN / 16 || octave > INT_MAX / 16)
        return 0;
    *semitone = (int)octave * 12 + step;
    return 1;
}

struct LessonPitch
{
    int index;
    int semitone;
    int written_pitch;
};

static int compare_lesson_pitches(const void* first, const void* second)
{
    const struct LessonPitch* a = first;
    const struct LessonPitch* b = second;
    if (a->written_pitch != b->written_pitch)
        return b->written_pitch - a->written_pitch;
    if (a->semitone != b->semitone)
        return a->semitone < b->semitone ? -1 : 1;
    return a->index - b->index;
}

static void number_lesson_pitches(void)
{
    struct LessonPitch pitches[ANIMAL_TALK_MAX_PITCHES];
    int count = 0;
    memset(game.pitch_numbers, 0, sizeof(game.pitch_numbers));
    for (int i = 0; i < game.round.note_count; ++i)
    {
        int index = game.round.notes[i].pitch;
        if (game.pitch_numbers[index])
            continue;
        game.pitch_numbers[index] = 1;
        struct LessonPitch pitch = { .index = index };
        pitch.written_pitch = read_pitch_semitone(game.rounds.pitches[index].name, &pitch.semitone);
        pitches[count++] = pitch;
    }

    // Keep custom pitch names valid and put them after named pitches in declaration order.
    qsort(pitches, count, sizeof(pitches[0]), compare_lesson_pitches);
    int number = 0;
    for (int i = 0; i < count; ++i)
    {
        if (!i || !pitches[i].written_pitch || pitches[i].semitone != pitches[i - 1].semitone)
            ++number;
        game.pitch_numbers[pitches[i].index] = number;
    }
}

static void set_lesson(const struct AnimalTalkLesson* plan, int note_count)
{
    int slots[PLAYER_COUNT], count = 0;
    for (int i = 0; i < PLAYER_COUNT; ++i)
        if (game.players[i].token[0])
            slots[count++] = i;
    /* A short lesson leaves the unused entries in the shuffled roster without pads. */
    shuffle(slots, count);

    int palette[ANIMAL_TALK_MAX_COLOURS];
    for (int i = 0; i < game.vocabulary.rhythm.count; ++i)
        palette[i] = i;
    shuffle(palette, game.vocabulary.rhythm.count);

    memset(&game.lesson, 0, sizeof(game.lesson));
    for (int i = 0; i < count; ++i)
    {
        struct AnimalTalkPads* pads = &game.lesson.players[slots[i]];
        *pads = plan->players[i];
        for (int j = 0; j < pads->count; ++j)
            pads->entries[j].colour = palette[pads->entries[j].colour];
    }
    for (int i = 0; i < note_count; ++i)
    {
        game.lesson.notes[i] = plan->notes[i];
        game.lesson.notes[i].player = slots[plan->notes[i].player];
    }
}

static int start_lesson(int round, int count)
{
    const struct AnimalTalkRound* entry = &game.rounds.entries[round];
    struct AnimalTalkLesson plan;
    if (!AnimalTalk_assign_pads(entry, lesson_player_count(entry, count), game.vocabulary.rhythm.count, &plan))
        return 0;

    game.active_round = round;
    game.round = *entry;
    set_lesson(&plan, game.round.note_count);
    number_lesson_pitches();
    reset_attempt();
    game.round_id = 0;
    game.backing = game.backings[round];
    game.vocal = game.vocals[round];
    schedule_section(0, 0, 0, 0, 100);
    SoundPlayer_clear_notes();
    game.phase = LESSON;
    game.players_changed = 1;
    return 1;
}

static const char* start_teach(void)
{
    if (game.phase != LOBBY)
        return "{\"result\":\"busy\"}";
    if (learned_count() == game.vocabulary.teachable_count)
        return "{\"result\":\"all_learned\"}";

    int count = joined_players();
    if (count < 2)
        return "{\"result\":\"waiting_for_players\"}";
    int round = next_round_for_players(count);
    if (round < 0 || !start_lesson(round, count))
        return "{\"result\":\"no_round\"}";

    memset(game.tried_rounds, 0, sizeof(game.tried_rounds));
    game.tried_rounds[round] = 1;
    return NULL;
}

static const char* change_lesson(void)
{
    int count = joined_players();
    int round = different_round_for_players(count);
    if (round < 0 || !start_lesson(round, count))
        return "{\"result\":\"no_alternative\"}";

    if (game.tried_rounds[round])
        memset(game.tried_rounds, 0, sizeof(game.tried_rounds));
    game.tried_rounds[round] = 1;
    return NULL;
}

static void escape_json_text(const char* text, char* escaped)
{
    while (*text)
    {
        if (*text == '"' || *text == '\\')
            *escaped++ = '\\';
        *escaped++ = *text++;
    }
    *escaped = '\0';
}

static int write_palette(char* response, size_t size, const struct AnimalTalkPalette* palette)
{
    int length = snprintf(response, size, "[");
    for (int i = 0; i < palette->count; ++i)
    {
        const struct AnimalTalkColour* colour = &palette->colours[i];
        char name[2 * ANIMAL_TALK_COLOUR_NAME_SIZE];
        escape_json_text(colour->name, name);
        length += snprintf(response + length, size - length, "%s{\"name\":\"%s\",\"rgb\":\"#%06x\"}",
                           i ? "," : "", name, (unsigned int)colour->rgb);
    }
    return length + snprintf(response + length, size - length, "]");
}

static const char* palette_reply(char* response, size_t size)
{
    int length = snprintf(response, size, "{\"result\":\"ok\",\"block_length\":%d,\"preview_ms\":%d,\"rhythm\":",
                          game.vocabulary.block_length, CALIBRATION_MS);
    length += write_palette(response + length, size - length, &game.vocabulary.rhythm);
    length += snprintf(response + length, size - length, ",\"language\":");
    length += write_palette(response + length, size - length, &game.vocabulary.language);
    snprintf(response + length, size - length, "}");
    return response;
}

static const char* preview_colours(char* colours)
{
    static const char hex[] = "0123456789abcdefABCDEF";
    if (strlen(colours) != 13 || colours[6] != ' ' ||
        strspn(colours, hex) != 6 || strspn(colours + 7, hex) != 6)
        return "{\"result\":\"invalid\"}";
    if (game.phase != LOBBY && game.phase != CALIBRATION)
        return "{\"result\":\"busy\"}";

    colours[6] = '\0';
    game.calibration_first = (ws2811_led_t)strtoul(colours, NULL, 16);
    game.calibration_second = (ws2811_led_t)strtoul(colours + 7, NULL, 16);
    game.calibration_end = animal_talk_source.current_time + (uint64_t)CALIBRATION_MS * 1000000;
    schedule_section(0, 0, 0, 0, 100);
    game.phase = CALIBRATION;
    return "{\"result\":\"ok\"}";
}

static const char* join_info(char* response, size_t size)
{
    char prompt[2 * sizeof(game.vocabulary.join_prompt)];
    escape_json_text(game.vocabulary.join_prompt, prompt);

    char brackets[64] = "null";
    if (game.vocabulary.has_groups)
    {
        const int (*group)[2] = game.vocabulary.group_colours;
        const struct AnimalTalkColour* colours = game.vocabulary.language.colours;
        snprintf(brackets, sizeof(brackets), "[[\"#%06x\",\"#%06x\"],[\"#%06x\",\"#%06x\"]]",
                 language_swatch_rgb(colours[group[0][0]].rgb),
                 language_swatch_rgb(colours[group[0][1]].rgb),
                 language_swatch_rgb(colours[group[1][0]].rgb),
                 language_swatch_rgb(colours[group[1][1]].rgb));
    }
    snprintf(response, size, "{\"result\":\"ok\",\"prompt\":\"%s\",\"brackets\":%s,\"phase\":\"%s\"}",
             prompt, brackets, phase_names[game.phase]);
    return response;
}

#ifdef ANIMAL_TALK_TEST
static const char* test_snapshot(void)
{
    static char snapshot[512 + ANIMAL_TALK_MAX_PLAYERS * 36 + ANIMAL_TALK_MAX_NOTES * 96];
    int used = snprintf(snapshot, sizeof(snapshot),
                        "{\"result\":\"ok\",\"phase\":\"%s\",\"round\":%d,\"difficulty\":%d,\"attempt\":\"%llu\","
                        "\"audible\":%llu,\"submitted\":%llu,\"backing_start\":%llu,\"section_end\":%llu,"
                        "\"tolerance\":%llu,\"pending_notes\":%d,"
                        "\"first_tap_phase\":\"%s\",\"first_tap_frame\":%llu,\"sessions\":[",
                        phase_names[game.phase], game.round.number, game.round.difficulty, (unsigned long long)game.round_id,
                        (unsigned long long)SoundPlayer_audible_frame(), (unsigned long long)SoundPlayer_next_frame(),
                        (unsigned long long)game.backing_start, (unsigned long long)game.section_end,
                        (unsigned long long)game.round.tolerance_frames, AnimalTalkTest_pending_notes(),
                        test_first_tap.phase ? test_first_tap.phase : "", (unsigned long long)test_first_tap.frame);
    for (int i = 0; i < PLAYER_COUNT; ++i)
        used += snprintf(snapshot + used, sizeof(snapshot) - used, "%s\"%s\"", i ? "," : "", game.players[i].token);
    used += snprintf(snapshot + used, sizeof(snapshot) - used, "],\"events\":[");
    for (int i = 0; i < game.round.note_count; ++i)
    {
        const struct AnimalTalkNote* note = &game.round.notes[i];
        const struct AnimalTalkAssignedNote* assignment = &game.lesson.notes[i];
        used += snprintf(snapshot + used, sizeof(snapshot) - used,
                         "%s{\"offset\":%llu,\"duration\":%llu,\"player\":%d,\"pad\":%d,\"matched\":%d}",
                         i ? "," : "", (unsigned long long)note->offset_frames,
                         (unsigned long long)note->duration_frames, assignment->player, assignment->pad, game.matched[i]);
    }
    snprintf(snapshot + used, sizeof(snapshot) - used, "]}");
    return snapshot;
}
#endif

static const char* handle_request(char* request, char* response, size_t size)
{
    if (!game.ready)
        return "{\"result\":\"audio_unavailable\"}";
#ifdef ANIMAL_TALK_TEST
    if (!strcmp(request, "test_snapshot"))
        return test_snapshot();
#endif
    if (!strcmp(request, "join_info"))
        return join_info(response, size);
    if (!strcmp(request, "report"))
    {
        if (game.timeline_report && game.timeline_report[0])
            return game.timeline_report;
        return game.report[0] ? game.report : "{\"result\":\"pending\"}";
    }

    if (!strcmp(request, "admin_status"))
        return admin_reply(response, size);
    if (!strcmp(request, "admin_reset"))
    {
        if (!save_progress((struct AnimalTalkProgress){0}))
            return "{\"result\":\"progress_unavailable\"}";
        reset_progress();
        return admin_reply(response, size);
    }
    if (!strcmp(request, "admin_grant"))
    {
        if (game.phase != LOBBY)
            return "{\"result\":\"busy\"}";
        if (learned_count() == game.vocabulary.teachable_count)
            return "{\"result\":\"all_learned\"}";
        start_reveal(SoundPlayer_audible_frame());
        return admin_reply(response, size);
    }
    if (!strcmp(request, "admin_super_tap"))
    {
        if (game.phase != COUNT_IN && game.phase != RESPONSE)
            return "{\"result\":\"wrong_phase\"}";
        game.super_tap = 1;
        return admin_reply(response, size);
    }

    if (!strcmp(request, "calibration_palette"))
        return palette_reply(response, size);
    static const char preview_prefix[] = "calibration_preview ";
    if (!strncmp(request, preview_prefix, sizeof(preview_prefix) - 1))
        return preview_colours(request + sizeof(preview_prefix) - 1);
    if (!strcmp(request, "calibration_stop"))
    {
        if (game.phase == CALIBRATION)
            game.phase = LOBBY;
        return "{\"result\":\"ok\"}";
    }

    char* token = strchr(request, ' ');
    if (!token || strlen(token + 1) != TOKEN_LENGTH ||
        strspn(token + 1, "0123456789abcdef") != TOKEN_LENGTH)
        return "{\"result\":\"invalid\"}";
    *token++ = '\0';

    int player = find_player_slot(token);

    int personal_join = !strncmp(request, "join:", 5);
    if (personal_join || !strcmp(request, "start") || !strcmp(request, "join"))
    {
        int clue = -1;
        if (personal_join)
        {
            clue = AnimalTalk_find_clue(&game.vocabulary, request + 5);
            if (clue < 0)
                return "{\"result\":\"clue_not_found\"}";
        }
        if (player < 0)
        {
            player = first_empty_player_slot();
            if (player < 0)
                return "{\"result\":\"full\"}";
            strcpy(game.players[player].token, token);
            game.players[player].clue_index = clue;
            game.players_changed = 1;
        }
        else if (personal_join && game.players[player].clue_index != clue)
        {
            if (game.phase != LOBBY)
                return "{\"result\":\"busy\"}";
            game.players[player].clue_index = clue;
            game.players_changed = 1;
        }
    }
    else if (player < 0)
        return "{\"result\":\"join_required\"}";
    else if (!strcmp(request, "leave"))
    {
        if (in_lesson(player))
            end_lesson();
        game.players[player].token[0] = '\0';
        game.players_changed = 1;
        if (game.updates)
            publish_player(token, -1);
        record_activity(0);
        return "{\"result\":\"ok\"}";
    }
    else if (!strcmp(request, "tap") || !strcmp(request, "tap/1"))
        return play_tap(player, 0, response, size);
    else if (!strcmp(request, "tap/2"))
        return play_tap(player, 1, response, size);
    else if (!strcmp(request, "vocabulary"))
    {
        record_activity(0);
        return vocabulary_reply();
    }
    else if (!strncmp(request, "word:", 5))
    {
        const char* error = show_learned_word(request + 5);
        if (error)
            return error;
    }
    else if (!strcmp(request, "show"))
    {
        if (game.phase != LOBBY)
            return "{\"result\":\"busy\"}";
        int clue = game.players[player].clue_index;
        if (clue < 0)
            return "{\"result\":\"no_clue\"}";
        start_show(&game.vocabulary.clues[clue]);
    }
    else if (!strcmp(request, "intro"))
    {
        if (game.phase != LOBBY)
            return "{\"result\":\"busy\"}";
        if (!game.intro_sound)
            return "{\"result\":\"no_intro\"}";
        start_intro();
    }
    else if (!strcmp(request, "teach"))
    {
        const char* error = start_teach();
        if (error)
            return error;
    }
    else if (strcmp(request, "status"))
    {
        if (!waiting_for_lesson())
            return "{\"result\":\"busy\"}";

        if (!strcmp(request, "demo"))
        {
            if (!start_demo())
                return "{\"result\":\"audio_unavailable\"}";
        }
        else if (!strcmp(request, "play"))
            start_response();
        else if (!strcmp(request, "different_lesson"))
        {
            const char* error = change_lesson();
            if (error)
                return error;
        }
        else if (!strcmp(request, "cancel"))
            end_lesson();
        else
            return "{\"result\":\"wrong_phase\"}";
    }

    if (strcmp(request, "status"))
        record_activity(0);
    show_state(response, size, player);
    return response;
}

static const char* handle_action(char* request, char* action_id, char* buffer, size_t size)
{
    if (!action_id)
        return handle_request(request, buffer, size);

    for (int i = 0; i < RECENT_ACTION_COUNT; ++i)
        if (!strcmp(game.recent_actions[i].request, request))
            return game.recent_actions[i].reply;

    // The request parser splits the command and its session token in place.
    unsigned int slot = game.next_action++ % RECENT_ACTION_COUNT;
    strcpy(game.recent_actions[slot].request, request);
    *action_id = '\0';
    const char* response = handle_request(request, buffer, size);
    if (strlen(response) < ACTION_REPLY_SIZE)
        strcpy(game.recent_actions[slot].reply, response);
    else
        game.recent_actions[slot].request[0] = '\0';
    return response;
}

static void poll_requests(void)
{
    if (!game.reply)
        return;
    /* Bound work on the LED thread even if clients keep sending. */
    for (int i = 0; i < 8; ++i)
    {
        char request[ACTION_REQUEST_SIZE];
        int size = zmq_recv(game.reply, request, sizeof(request) - 1, ZMQ_DONTWAIT);
        if (size < 0)
            return;
        char buffer[REPLY_SIZE];
        const char* response = "{\"result\":\"invalid\"}";
        if ((size_t)size < sizeof(request) && !memchr(request, '\0', size))
        {
            request[size] = '\0';
            char* token = strchr(request, ' ');
            char* action_id = token ? strchr(token + 1, ' ') : NULL;
            if (action_id && (action_id - token != TOKEN_LENGTH + 1 ||
                              strlen(action_id + 1) != ACTION_ID_LENGTH ||
                              strspn(action_id + 1, "0123456789abcdef") != ACTION_ID_LENGTH))
                action_id = NULL;
#ifdef ANIMAL_TALK_TEST
            size_t action = strcspn(request, " ");
            if (!test_first_tap.phase && (game.phase == COUNT_IN || game.phase == RESPONSE) &&
                ((action == 3 && !strncmp(request, "tap", action)) ||
                 (action == 5 && (!strncmp(request, "tap/1", action) || !strncmp(request, "tap/2", action)))))
            {
                test_first_tap.phase = phase_names[game.phase];
                test_first_tap.frame = SoundPlayer_audible_frame();
            }
            if (action_id)
                *action_id = '\0';
            if (strcmp(request, "test_snapshot") &&
                strspn(request, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_:/0123456789-") >= action)
                AnimalTalkTest_trace("command", "\"action\":\"%.*s\",\"slot\":%d,\"phase\":\"%s\",\"audible\":%llu",
                                     (int)action, request, request[action] ? find_player_slot(request + action + 1) : -1,
                                     phase_names[game.phase], (unsigned long long)SoundPlayer_audible_frame());
            if (action_id)
                *action_id = ' ';
#endif
            response = handle_action(request, action_id, buffer, sizeof(buffer));
        }
        zmq_send(game.reply, response, strlen(response), 0);
    }
}

static int AnimalTalk_update(int frame, ws2811_t* strip)
{
    (void)frame;
    if (game.ready && !SoundPlayer_update(animal_talk_source.current_time))
        game.ready = 0;

    if (game.progress.expires && time(NULL) >= game.progress.expires)
        reset_progress();

    uint64_t audible = SoundPlayer_audible_frame();
    if (game.phase == INTRO && audible >= game.section_end)
        game.phase = LOBBY;
    if (game.phase == FEEDBACK && audible >= game.feedback_end)
    {
        if (game.response_success)
        {
            game.lesson = (struct AnimalTalkLesson){0};
            game.phase = REWARD;
        }
        else
            game.phase = RESULT;
    }
    if (game.phase == REWARD && audible >= game.section_end)
        start_reveal(game.section_end);
    if (game.phase == DEMONSTRATION && audible >= game.section_end)
        game.phase = READY;
    if (game.phase == COUNT_IN && audible >= game.backing_start)
        game.phase = RESPONSE;
    if (game.phase == RESPONSE && audible >= game.section_end)
        finish_response();

    if (game.phase == CALIBRATION && animal_talk_source.current_time >= game.calibration_end)
        game.phase = LOBBY;
    int sign = displayed_sign(audible);
    enum RoundPhase phase_before_requests = game.phase;
    poll_requests();
    if (game.ready && phase_before_requests != game.phase &&
        (game.phase == DEMONSTRATION || game.phase == COUNT_IN))
        game.ready = SoundPlayer_update(animal_talk_source.current_time);
    publish_updates();
#ifdef ANIMAL_TALK_TEST
    static int previous_phase = -1;
    AnimalTalkTest_trace("clock", "\"audible\":%llu,\"submitted\":%llu",
                         (unsigned long long)audible, (unsigned long long)SoundPlayer_next_frame());
    if (previous_phase != (int)game.phase)
    {
        AnimalTalkTest_trace("phase", "\"phase\":\"%s\",\"audible\":%llu",
                             phase_names[game.phase], (unsigned long long)audible);
        previous_phase = game.phase;
    }
#endif

    ws2811_led_t first = 0, second = 0;
    if (sign >= 0)
    {
        const int* colours = sign < ANIMAL_TALK_MAX_WORDS ? game.vocabulary.words[sign].colours :
                            game.vocabulary.group_colours[sign - ANIMAL_TALK_OPEN_GROUP];
        first = game.vocabulary.language.colours[colours[0]].rgb;
        second = game.vocabulary.language.colours[colours[1]].rgb;
    }
    else if (game.phase == CALIBRATION)
    {
        first = game.calibration_first;
        second = game.calibration_second;
    }
    else if (waiting_for_lesson() || game.phase == COUNT_IN || game.phase == RESPONSE || game.phase == FEEDBACK ||
             (game.phase == DEMONSTRATION && audible >= game.backing_start))
    {
        unsigned int tag = SoundPlayer_audible_tag();
        if (tag)
        {
            int player = (int)(tag - 1) / ANIMAL_TALK_PADS_PER_PLAYER;
            int pad = (int)(tag - 1) % ANIMAL_TALK_PADS_PER_PLAYER;
            first = second = rhythm_rgb(game.lesson.players[player].entries[pad].colour);
        }
    }
    if (sign >= 0 && game.phase == REVEAL && audible >= game.reveal_wave_start)
    {
        game.shown_first = first;
        game.shown_second = second;
        draw_reveal_animation(strip->channel[0].leds, animal_talk_source.n_leds, first, second, audible);
        return 1;
    }
    if (first == game.shown_first && second == game.shown_second)
        return 0;
#ifdef ANIMAL_TALK_TEST
    AnimalTalkTest_trace("led", "\"first\":%u,\"second\":%u,\"audible\":%llu",
                         (unsigned int)first, (unsigned int)second, (unsigned long long)audible);
#endif
    game.shown_first = first;
    game.shown_second = second;
    int block = game.vocabulary.block_length;
    for (int i = 0; i < animal_talk_source.n_leds; ++i)
        strip->channel[0].leds[i] = first == second || (i / block) % 2 == 0 ? first : second;
    return 1;
}

static void AnimalTalk_destruct(void)
{
    if (game.reply)
        zmq_close(game.reply);
    if (game.updates)
        zmq_close(game.updates);
    if (game.context)
        zmq_ctx_term(game.context);
    if (game.owns_audio)
        SoundPlayer_destruct();
    free(game.played);
    free(game.timeline_report);
    memset(&game, 0, sizeof(game));
}


static int load_assets(void)
{
    game.vocabulary_path = getenv("ANIMAL_TALK_VOCABULARY");
    if (!game.vocabulary_path || !*game.vocabulary_path)
        game.vocabulary_path = "animal_talk/vocabulary.ini";
    const char* rounds_path = getenv("ANIMAL_TALK_ROUNDS");
    if (!rounds_path || !*rounds_path)
        rounds_path = "animal_talk/rounds.ini";
    if (!AnimalTalk_load_vocabulary(game.vocabulary_path, &game.vocabulary) ||
        !AnimalTalk_load_rounds(rounds_path, &game.rounds))
        return 0;

    game.owns_audio = 1;
    game.tick = SoundPlayer_load_clip("sound/animal_talk/tick.wav");
    if (!game.tick)
        return 0;
    for (int i = 0; i < game.rounds.pitch_count; ++i)
    {
        game.pitches[i] = SoundPlayer_load_clip(game.rounds.pitches[i].wav);
        if (!game.pitches[i])
            return 0;
    }
    game.success_sound = SoundPlayer_load_clip("sound/level_cleared.wav");
    game.failure_sound = SoundPlayer_load_clip("sound/level_failed.wav");
    if (!game.success_sound)
        game.success_sound = game.tick;
    if (!game.failure_sound)
        game.failure_sound = game.tick;

    if (game.vocabulary.intro_wav[0])
    {
        game.intro_sound = SoundPlayer_load_clip(game.vocabulary.intro_wav);
        if (!game.intro_sound)
            return 0;
    }
    if (game.vocabulary.reveal.wav[0])
    {
        game.reveal_announcement = SoundPlayer_load_clip(game.vocabulary.reveal.wav);
        if (!game.reveal_announcement)
            return 0;
    }
    for (int i = 0; i < game.vocabulary.word_count; ++i)
    {
        if (!game.vocabulary.words[i].teachable)
            continue;
        const struct AnimalTalkWord* word = &game.vocabulary.words[i];
        game.glosses[i] = SoundPlayer_load_clip(word->wav);
        if (!game.glosses[i])
            return 0;
        if (word->entish_wav[0])
        {
            game.pronunciations[i] = SoundPlayer_load_clip(word->entish_wav);
            if (!game.pronunciations[i])
                return 0;
        }
    }
    for (int index = 0; index < game.rounds.count; ++index)
    {
        const struct AnimalTalkRound* round = &game.rounds.entries[index];
        game.backings[index] = SoundPlayer_load_clip(round->backing);
        if (SoundPlayer_clip_frames(game.backings[index]) < round->end_frame)
        {
            fprintf(stderr, "Animal Talk config: round.%d excerpt exceeds %s\n", round->number, round->backing);
            return 0;
        }
        if (SoundPlayer_clip_frames(game.backings[index]) < round->reward_end_frame)
        {
            fprintf(stderr, "Animal Talk config: round.%d reward_end_ms exceeds backing WAV %s\n",
                    round->number, round->backing);
            return 0;
        }
        game.vocals[index] = SoundPlayer_load_clip(round->vocal);
        if (SoundPlayer_clip_frames(game.vocals[index]) < round->reward_end_frame)
        {
            fprintf(stderr, "Animal Talk config: round.%d reward_end_ms exceeds vocal WAV %s\n",
                    round->number, round->vocal);
            return 0;
        }
        for (int i = 0; i < round->note_count; ++i)
        {
            const struct AnimalTalkNote* note = &round->notes[i];
            uint64_t held = note->duration_frames > round->beat_frames ? note->duration_frames : round->beat_frames;
            if (SoundPlayer_clip_frames(game.pitches[note->pitch]) < held + game.rounds.envelope.release_frames)
            {
                fprintf(stderr, "Animal Talk config: round.%d %s sample must cover the longest note or practice beat plus release\n",
                        round->number, game.rounds.pitches[note->pitch].name);
                return 0;
            }
        }
        printf("Animal Talk loaded round.%d from %s\n", round->number, round->backing);
    }
    return 1;
}

static void AnimalTalk_init(int n_leds, int time_speed, uint64_t now)
{
    BasicSource_init(&animal_talk_source, n_leds, time_speed, NULL, now);
    game.shown_first = (ws2811_led_t)-1;
    game.random = now ? now : 1;
    game.state_revision = now;
    game.context = zmq_ctx_new();
    if (game.context)
    {
        game.reply = zmq_socket(game.context, ZMQ_REP);
        game.updates = zmq_socket(game.context, ZMQ_XPUB);
    }
    const int linger = 0;
    const int subscriptions = 1;
    const char* endpoint = "tcp://127.0.0.1:5557";
    const char* updates = "tcp://127.0.0.1:5558";
#ifdef ANIMAL_TALK_TEST
    endpoint = getenv("ANIMAL_TALK_TEST_ENDPOINT");
    updates = getenv("ANIMAL_TALK_TEST_UPDATES");
#endif
    if (!game.reply || !game.updates || !endpoint || !updates ||
        zmq_setsockopt(game.reply, ZMQ_LINGER, &linger, sizeof(linger)) ||
        zmq_setsockopt(game.updates, ZMQ_LINGER, &linger, sizeof(linger)) ||
        zmq_setsockopt(game.updates, ZMQ_XPUB_VERBOSE, &subscriptions, sizeof(subscriptions)) ||
        zmq_bind(game.reply, endpoint) || zmq_bind(game.updates, updates))
    {
        fprintf(stderr, "Animal Talk cannot open controller endpoint: %s\n", zmq_strerror(zmq_errno()));
        AnimalTalk_destruct();
        game.shown_first = (ws2811_led_t)-1;
        return;
    }

    const char* device = getenv("ANIMAL_TALK_PCM");
    if (load_assets())
    {
        game.progress_path = getenv("ANIMAL_TALK_PROGRESS");
        if (!game.progress_path || !*game.progress_path)
        {
            game.progress_path = "animal_talk/progress";
#ifndef __linux__
            FILE* config = fopen("animal_talk/rounds.ini", "r");
            if (config)
                fclose(config);
            else
                game.progress_path = "../animal_talk/progress";
#endif
        }
        game.progress = AnimalTalk_read_progress(game.progress_path, game.vocabulary_path,
                                                 &game.vocabulary, &game.rounds, time(NULL));
        game.vocabulary_revision = now;
        game.ready = SoundPlayer_init(device && *device ? device : NULL, now, SCHEDULED_BUFFER_MS);
        if (game.ready && game.intro_sound && !game.progress.intro_played)
            start_intro();
    }
}

static void AnimalTalk_construct(void)
{
    BasicSource_construct(&animal_talk_source);
    animal_talk_source.init = AnimalTalk_init;
    animal_talk_source.update = AnimalTalk_update;
    animal_talk_source.destruct = AnimalTalk_destruct;
}

BasicSource animal_talk_source = { .construct = AnimalTalk_construct };
