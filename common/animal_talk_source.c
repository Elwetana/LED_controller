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
#include "animal_talk_rounds.h"
#include "animal_talk_progress.h"
#include "animal_talk_vocabulary.h"
#include "sound_player.h"

enum
{
    COUNT_IN_BEATS = 4,
    PLAYER_COUNT = ANIMAL_TALK_MAX_PLAYERS,
    TICK_SAMPLE = 2,
    TICK_FRAMES = SOUND_PLAYER_SAMPLE_RATE * 35 / 1000,
    MAX_EXTRA_TAP_DETAILS = 64,
    TOKEN_LENGTH = 32,
    CALIBRATION_MS = 5000,
    REPLY_SIZE = 96 + 64 * (ANIMAL_TALK_MAX_COLOURS + ANIMAL_TALK_RHYTHM_COLOUR_COUNT)
};

enum RoundPhase
{
    LOBBY, LESSON, DEMONSTRATION, READY, COUNT_IN, RESPONSE, FAILURE, RESULT, SHOWING, REVEAL, WORD_PREVIEW, CALIBRATION
};

static const char* const phase_names[] =
{
    "lobby", "lesson", "demo", "ready", "count_in", "response", "failure", "result", "showing", "reveal", "word_preview", "calibration"
};

static const struct
{
    const char* note;
    enum AnimalTalkRhythmColour colour;
    int sample;
} parts[PLAYER_COUNT] =
{
    {"C5", ANIMAL_TALK_BLUE, 0},
    {"G5", ANIMAL_TALK_RED, 1},
    {"C5", ANIMAL_TALK_GOLD, 0},
    {"G5", ANIMAL_TALK_BLUE, 1},
    {"C5", ANIMAL_TALK_RED, 0},
    {"G5", ANIMAL_TALK_GOLD, 1}
};

static struct
{
    void* context;
    void* reply;
    int ready;
    int owns_audio;
    char tokens[PLAYER_COUNT][TOKEN_LENGTH + 1];
    int lead_player;
    enum RoundPhase phase;
    struct AnimalTalkRound round;
    SoundClip* backing;
    SoundClip* sounds[TICK_SAMPLE + 1];
    struct AnimalTalkRounds rounds;
    SoundClip* backings[ANIMAL_TALK_MAX_ROUNDS];
    int next_round[PLAYER_COUNT + 1];
    struct AnimalTalkVocabulary vocabulary;
    SoundClip* glosses[ANIMAL_TALK_MAX_WORDS];
    time_t progress_expires;
    const char* progress_path;
    const char* vocabulary_path;
    int progress_error;
    uint64_t vocabulary_revision;
    SoundClip* success_sound;
    SoundClip* failure_sound;
    SoundClip* attention_sound;
    uint64_t random;
    int clue_part;
    int clue_word;
    int sign_word;
    uint64_t sign_start;
    uint64_t sign_end;
    uint64_t reveal_again;
    char vocabulary_reply[64 + 256 * ANIMAL_TALK_MAX_WORDS];
    struct SoundPlayerCue backing_cue;
    struct SoundPlayerCue live_cue;
    struct SoundPlayerCue cues[COUNT_IN_BEATS + ANIMAL_TALK_MAX_NOTES];
    uint64_t backing_start;
    uint64_t section_end;
    uint64_t round_id;
    int matched[ANIMAL_TALK_MAX_NOTES];
    int timing_ms[ANIMAL_TALK_MAX_NOTES];
    unsigned int extra;
    struct
    {
        int player;
        int offset_ms;
    } extra_taps[MAX_EXTRA_TAP_DETAILS];
    char report[256 + 16 * ANIMAL_TALK_MAX_NOTES + 72 * MAX_EXTRA_TAP_DETAILS];
    uint64_t calibration_end;
    ws2811_led_t calibration_first;
    ws2811_led_t calibration_second;
    ws2811_led_t shown_first;
    ws2811_led_t shown_second;
} game;

static int learned_count(void)
{
    int count = 0;
    for (int i = 0; i < game.vocabulary.word_count; ++i)
        count += game.vocabulary.words[i].learned;
    return count;
}

static int save_progress(time_t expires)
{
    int saved = AnimalTalk_write_progress(game.progress_path, game.vocabulary_path, &game.vocabulary, expires);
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
    if (changed || expires != game.progress_expires)
    {
        game.progress_expires = expires;
        if (learned_count())
            save_progress(expires);
    }
}

static int joined_players(void)
{
    int count = 0;
    for (int i = 0; i < PLAYER_COUNT; ++i)
        count += game.tokens[i][0] != '\0';
    return count;
}

static unsigned int rhythm_rgb(int player)
{
    return game.vocabulary.rhythm_colours[parts[player].colour];
}

static int next_round_for_players(int players)
{
    int start = game.next_round[players];
    int preferred = game.rounds.preferred;
    if (!start && game.rounds.entries[preferred].player_count == players)
        start = preferred;

    for (int i = 0; i < game.rounds.count; ++i)
    {
        int index = (start + i) % game.rounds.count;
        if (game.rounds.entries[index].player_count == players)
            return index;
    }
    return -1;
}

static void show_state(char* response, size_t size, int player)
{
    int players = joined_players();
    snprintf(response, size,
             "{\"result\":\"ok\",\"note\":\"%s\",\"colour\":\"#%06x\",\"phase\":\"%s\","
             "\"leader\":%s,\"players\":%d,\"part_of_lesson\":%s,\"round_id\":\"%llu\","
             "\"learned\":%d,\"vocabulary_revision\":\"%llu\",\"vocabulary_total\":%d,\"can_teach\":%s}",
             parts[player].note, rhythm_rgb(player), phase_names[game.phase],
             player == game.lead_player ? "true" : "false", players,
             game.lead_player >= 0 && player < game.round.player_count ? "true" : "false",
             (unsigned long long)game.round_id, learned_count(),
             (unsigned long long)game.vocabulary_revision, game.vocabulary.word_count,
             next_round_for_players(players) >= 0 ? "true" : "false");
}

static void schedule_section(int cue_count, uint64_t backing_start, uint64_t backing_end)
{
    game.backing_cue = (struct SoundPlayerCue){
        game.backing, backing_start, backing_end, 0, game.round.start_frame, 0
    };
    SoundPlayer_schedule(SOUND_BACKING, &game.backing_cue, backing_end > backing_start ? 1 : 0);
    SoundPlayer_schedule(SOUND_EFFECT, game.cues, cue_count);
}

/* Players can share a pitch sample and have different LED colours.
 * Live and demo cues use the player slot plus one as the tag. Zero is untagged.
 */
static void trigger_note(int player, uint64_t start, uint64_t end)
{
    game.live_cue = (struct SoundPlayerCue){game.sounds[parts[player].sample], start, end, 0, 0, (unsigned int)player + 1};
    SoundPlayer_schedule(SOUND_EFFECT, &game.live_cue, 1);
}



static uint64_t display_frames(int ms)
{
    return ((uint64_t)ms * SOUND_PLAYER_SAMPLE_RATE + 500) / 1000;
}

static void start_show(void)
{
    schedule_section(0, 0, 0);
    game.phase = SHOWING;
    game.clue_part = 0;
    game.clue_word = 0;
    game.sign_start = SoundPlayer_next_frame();
    game.sign_end = game.sign_start + display_frames(game.vocabulary.sign_ms);
}

static int draw_word(void)
{
    uint64_t options = game.vocabulary.word_count - learned_count();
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

    int remaining = (int)(random % options);
    for (int i = 0; i < game.vocabulary.word_count; ++i)
    {
        if (game.vocabulary.words[i].learned)
            continue;
        if (remaining == 0)
            return i;
        --remaining;
    }
    return -1;
}

static uint64_t add_effect(int cue, SoundClip* clip, uint64_t start)
{
    game.cues[cue] = (struct SoundPlayerCue){clip, start, 0, 0, 0, 0};
    return start + SoundPlayer_clip_frames(clip);
}

static void start_reveal(int after_lesson)
{
    int word = draw_word();
    if (word < 0)
        return;

    game.vocabulary.words[word].learned = 1;
    ++game.vocabulary_revision;
    record_activity(1);
    game.sign_word = word;
    game.lead_player = -1;
    game.phase = REVEAL;
    schedule_section(0, 0, 0);

    int cue = 0;
    uint64_t start = SoundPlayer_next_frame();
    if (after_lesson)
        start = add_effect(cue++, game.success_sound, start) + display_frames(180);
    start = add_effect(cue++, game.attention_sound, start) + display_frames(120);
    start = add_effect(cue++, game.attention_sound, start);

    uint64_t gap = display_frames(game.vocabulary.word_gap_ms);
    game.sign_start = start + gap;
    game.sign_end = game.sign_start + display_frames(game.vocabulary.sign_ms);
    uint64_t gloss_start = game.sign_end + gap;
    game.reveal_again = add_effect(cue++, game.glosses[word], gloss_start) + gap;
    SoundPlayer_schedule(SOUND_EFFECT, game.cues, cue);
}

static const char* show_learned_word(const char* name)
{
    if (game.phase != LOBBY)
        return "{\"result\":\"busy\"}";

    for (int i = 0; i < game.vocabulary.word_count; ++i)
        if (game.vocabulary.words[i].learned && !strcmp(game.vocabulary.words[i].name, name))
        {
            schedule_section(0, 0, 0);
            game.sign_word = i;
            game.sign_start = SoundPlayer_next_frame();
            game.sign_end = game.sign_start + display_frames(game.vocabulary.sign_ms);
            game.phase = WORD_PREVIEW;
            return NULL;
        }
    return "{\"result\":\"word_not_learned\"}";
}

static int displayed_word(uint64_t audible)
{
    if (game.phase == REVEAL)
    {
        uint64_t end = game.reveal_again + display_frames(game.vocabulary.sign_ms);
        if (audible >= end)
            game.phase = LOBBY;
        else if ((audible >= game.sign_start && audible < game.sign_end) || audible >= game.reveal_again)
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
        uint64_t duration = display_frames(game.vocabulary.sign_ms);
        while (audible >= game.sign_end)
        {
            const struct AnimalTalkCluePart* part = &game.vocabulary.parts[game.clue_part];
            int gap_ms = game.vocabulary.word_gap_ms;
            if (++game.clue_word == part->word_count)
            {
                if (++game.clue_part == game.vocabulary.part_count)
                {
                    game.phase = LOBBY;
                    return -1;
                }
                game.clue_word = 0;
                gap_ms = game.vocabulary.part_gap_ms;
            }
            game.sign_start = game.sign_end + display_frames(gap_ms);
            game.sign_end = game.sign_start + duration;
        }
        if (audible >= game.sign_start)
            return game.vocabulary.parts[game.clue_part].words[game.clue_word];
    }
    return -1;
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
        const struct AnimalTalkColour* first = &game.vocabulary.colours[word->colours[0]];
        const struct AnimalTalkColour* second = &game.vocabulary.colours[word->colours[1]];
        int written = snprintf(reply + length, size - length,
                               "{\"id\":\"%s\",\"gloss\":\"%s\",\"colours\":[{\"name\":\"%s\",\"rgb\":\"#%06x\"},"
                               "{\"name\":\"%s\",\"rgb\":\"#%06x\"}]},",
                               word->name, word->gloss, first->name, (unsigned int)first->rgb,
                               second->name, (unsigned int)second->rgb);
        if (written < 0 || (size_t)written >= size - length - 2)
            return "{\"result\":\"invalid\"}";
        length += written;
    }
    if (learned_count())
        --length;
    strcpy(reply + length, "]}");
    return reply;
}

static void prepare_count_in(void)
{
    uint64_t count_in_start = SoundPlayer_next_frame();
    for (int i = 0; i < COUNT_IN_BEATS; ++i)
    {
        uint64_t start = count_in_start + i * game.round.beat_frames;
        game.cues[i] = (struct SoundPlayerCue){game.sounds[TICK_SAMPLE], start, start + TICK_FRAMES, 0, 0, 0};
    }
    game.backing_start = count_in_start + COUNT_IN_BEATS * game.round.beat_frames;
    game.section_end = game.backing_start + (game.round.end_frame - game.round.start_frame);
}

static void start_demo(void)
{
    prepare_count_in();
    for (int i = 0; i < game.round.note_count; ++i)
    {
        const struct AnimalTalkNote* note = &game.round.notes[i];
        uint64_t start = game.backing_start + note->offset_frames;
        game.cues[COUNT_IN_BEATS + i] =
            (struct SoundPlayerCue){game.sounds[parts[note->player].sample], start,
                                    start + note->duration_frames, 0, 0, (unsigned int)note->player + 1};
    }
    schedule_section(COUNT_IN_BEATS + game.round.note_count, game.backing_start, game.section_end);
    game.phase = DEMONSTRATION;
}

static void start_response(void)
{
    prepare_count_in();
    game.round_id = animal_talk_source.current_time;
    memset(game.matched, 0, sizeof(game.matched));
    game.extra = 0;
    schedule_section(COUNT_IN_BEATS, game.backing_start, game.section_end);
    game.phase = COUNT_IN;
}


static void finish_response(void)
{
    int matches = 0;
    char timings[ANIMAL_TALK_MAX_NOTES][16];
    for (int i = 0; i < game.round.note_count; ++i)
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
                                               SOUND_PLAYER_SAMPLE_RATE), matches, game.round.note_count,
                          game.round.note_count - matches, game.extra);
    for (int i = 0; i < game.round.note_count; ++i)
        length += snprintf(game.report + length, sizeof(game.report) - length,
                           "%s%s", i ? "," : "", timings[i]);
    length += snprintf(game.report + length, sizeof(game.report) - length, "],\"extra_taps\":[");
    unsigned int recorded = game.extra < MAX_EXTRA_TAP_DETAILS ? game.extra : MAX_EXTRA_TAP_DETAILS;
    for (unsigned int i = 0; i < recorded; ++i)
    {
        length += snprintf(game.report + length, sizeof(game.report) - length,
                           "%s{\"note\":\"%s\",\"colour\":\"#%06x\",\"offset_ms\":%d}", i ? "," : "",
                           parts[game.extra_taps[i].player].note, rhythm_rgb(game.extra_taps[i].player),
                           game.extra_taps[i].offset_ms);
    }
    snprintf(game.report + length, sizeof(game.report) - length, "],\"extra_taps_omitted\":%u,\"success\":%s}}",
             game.extra - recorded, matches == game.round.note_count ? "true" : "false");

    schedule_section(0, 0, 0);
    if (matches == game.round.note_count)
        start_reveal(1);
    else
    {
        record_activity(0);
        game.section_end = add_effect(0, game.failure_sound, SoundPlayer_next_frame());
        SoundPlayer_schedule(SOUND_EFFECT, game.cues, 1);
        game.phase = FAILURE;
    }
}

static const char* play_tap(int player, char* response, size_t size)
{
    if (game.lead_player < 0 || player >= game.round.player_count ||
        game.phase == DEMONSTRATION || game.phase == COUNT_IN || game.phase == FAILURE)
        return "{\"result\":\"ignored\"}";

    record_activity(0);
    uint64_t start = SoundPlayer_next_frame();
    if (game.phase != RESPONSE)
    {
        trigger_note(player, start, start + game.round.beat_frames);
        return "{\"result\":\"ok\"}";
    }

    if (start < game.section_end)
    {
        uint64_t beats = (start - game.backing_start) / game.round.beat_frames;
        uint64_t end = game.backing_start + (beats + 1) * game.round.beat_frames;
        trigger_note(player, start, end < game.section_end ? end : game.section_end);
    }
    int64_t frame = (int64_t)SoundPlayer_audible_frame() - (int64_t)game.backing_start;
    int64_t tolerance = (int64_t)game.round.tolerance_frames;
    int64_t best_delta = 0;
    int best = -1;
    for (int i = 0; i < game.round.note_count; ++i)
    {
        const struct AnimalTalkNote* note = &game.round.notes[i];
        int64_t delta = frame - (int64_t)note->offset_frames;
        if (note->player == player && !game.matched[i] && llabs(delta) <= tolerance &&
            (best < 0 || llabs(delta) < llabs(best_delta)))
        {
            best = i;
            best_delta = delta;
        }
    }
    if (best >= 0)
    {
        game.matched[best] = 1;
        game.timing_ms[best] = (int)(best_delta * 1000 / SOUND_PLAYER_SAMPLE_RATE);
        snprintf(response, size,
                 "{\"result\":\"ok\",\"round_id\":\"%llu\",\"tap\":\"matched\","
                 "\"event\":%d,\"timing_ms\":%d}",
                 (unsigned long long)game.round_id, best + 1, game.timing_ms[best]);
        return response;
    }

    int offset_ms = (int)(frame * 1000 / SOUND_PLAYER_SAMPLE_RATE);
    if (game.extra < MAX_EXTRA_TAP_DETAILS)
    {
        game.extra_taps[game.extra].player = player;
        game.extra_taps[game.extra].offset_ms = offset_ms;
    }
    game.extra++;
    snprintf(response, size,
             "{\"result\":\"ok\",\"round_id\":\"%llu\",\"tap\":\"extra\",\"note\":\"%s\","
             "\"colour\":\"#%06x\",\"offset_ms\":%d}",
             (unsigned long long)game.round_id, parts[player].note, rhythm_rgb(player), offset_ms);
    return response;
}


static int waiting_for_lesson(void)
{
    return game.phase == LESSON || game.phase == READY || game.phase == RESULT;
}

static void end_lesson(void)
{
    if (game.phase == COUNT_IN || game.phase == RESPONSE)
        snprintf(game.report, sizeof(game.report), "{\"result\":\"cancelled\",\"round_id\":\"%llu\"}",
                 (unsigned long long)game.round_id);
    schedule_section(0, 0, 0);
    game.lead_player = -1;
    game.phase = LOBBY;
}

static void reset_progress(void)
{
    end_lesson();
    game.progress_expires = 0;
    for (int i = 0; i < game.vocabulary.word_count; ++i)
        game.vocabulary.words[i].learned = 0;
    ++game.vocabulary_revision;
    memset(game.next_round, 0, sizeof(game.next_round));
}

static const char* admin_reply(char* response, size_t size)
{
    snprintf(response, size,
             "{\"result\":\"ok\",\"phase\":\"%s\",\"learned\":%d,\"vocabulary_total\":%d}",
             phase_names[game.phase], learned_count(), game.vocabulary.word_count);
    return response;
}

static const char* start_teach(int* player)
{
    if (game.phase != LOBBY)
        return "{\"result\":\"busy\"}";
    if (learned_count() == game.vocabulary.word_count)
        return "{\"result\":\"all_learned\"}";

    int count = joined_players();
    if (count < 2)
        return "{\"result\":\"waiting_for_players\"}";
    int round = next_round_for_players(count);
    if (round < 0)
        return "{\"result\":\"no_round\"}";

    /* Keep assignments unless a vacant slot needs to be filled for this chart. */
    int role = 0;
    for (int i = 0; i < PLAYER_COUNT; ++i)
    {
        if (!game.tokens[i][0])
            continue;
        if (role != i)
        {
            memcpy(game.tokens[role], game.tokens[i], sizeof(game.tokens[role]));
            game.tokens[i][0] = '\0';
        }
        if (*player == i)
            game.lead_player = role;
        ++role;
    }
    *player = game.lead_player;
    game.round = game.rounds.entries[round];
    game.backing = game.backings[round];
    game.next_round[count] = round + 1;
    schedule_section(0, 0, 0);
    game.phase = LESSON;
    return NULL;
}

static const char* palette_reply(char* response, size_t size)
{
    int length = snprintf(response, size,
                          "{\"result\":\"ok\",\"block_length\":%d,\"preview_ms\":%d,\"rhythm\":[",
                          game.vocabulary.block_length, CALIBRATION_MS);
    for (int i = 0; i < ANIMAL_TALK_RHYTHM_COLOUR_COUNT; ++i)
        length += snprintf(response + length, size - length, "%s{\"name\":\"%s\",\"rgb\":\"#%06x\"}",
                           i ? "," : "", AnimalTalk_rhythm_colour_names[i],
                           (unsigned int)game.vocabulary.rhythm_colours[i]);
    length += snprintf(response + length, size - length, "],\"language\":[");
    for (int i = 0; i < game.vocabulary.colour_count; ++i)
    {
        const struct AnimalTalkColour* colour = &game.vocabulary.colours[i];
        length += snprintf(response + length, size - length, "%s{\"name\":\"%s\",\"rgb\":\"#%06x\"}",
                           i ? "," : "", colour->name, (unsigned int)colour->rgb);
    }
    snprintf(response + length, size - length, "]}");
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
    schedule_section(0, 0, 0);
    game.phase = CALIBRATION;
    return "{\"result\":\"ok\"}";
}

static const char* handle_request(char* request, char* response, size_t size)
{
    if (!game.ready)
        return "{\"result\":\"audio_unavailable\"}";
    if (!strcmp(request, "report"))
        return game.report[0] ? game.report : "{\"result\":\"pending\"}";

    if (!strcmp(request, "admin_status"))
        return admin_reply(response, size);
    if (!strcmp(request, "admin_reset"))
    {
        if (!save_progress(0))
            return "{\"result\":\"progress_unavailable\"}";
        reset_progress();
        return admin_reply(response, size);
    }
    if (!strcmp(request, "admin_grant"))
    {
        if (game.phase != LOBBY)
            return "{\"result\":\"busy\"}";
        if (learned_count() == game.vocabulary.word_count)
            return "{\"result\":\"all_learned\"}";
        start_reveal(0);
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

    int player = -1;
    int free_slot = -1;
    for (int i = 0; i < PLAYER_COUNT; ++i)
    {
        if (!strcmp(game.tokens[i], token))
            player = i;
        if (!game.tokens[i][0] && free_slot < 0)
            free_slot = i;
    }

    if (!strcmp(request, "start") || !strcmp(request, "join"))
    {
        if (player < 0)
        {
            if (free_slot < 0)
                return "{\"result\":\"full\"}";
            player = free_slot;
            memcpy(game.tokens[player], token, TOKEN_LENGTH + 1);
        }
    }
    else if (player < 0)
        return "{\"result\":\"join_required\"}";
    else if (!strcmp(request, "leave"))
    {
        if (game.lead_player >= 0 && player < game.round.player_count)
            end_lesson();
        game.tokens[player][0] = '\0';
        record_activity(0);
        return "{\"result\":\"ok\"}";
    }
    else if (!strcmp(request, "tap"))
        return play_tap(player, response, size);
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
        start_show();
    }
    else if (!strcmp(request, "teach"))
    {
        const char* error = start_teach(&player);
        if (error)
            return error;
    }
    else if (strcmp(request, "status"))
    {
        if (player != game.lead_player)
            return "{\"result\":\"leader_only\"}";
        if (!waiting_for_lesson())
            return "{\"result\":\"busy\"}";

        if (!strcmp(request, "demo"))
            start_demo();
        else if (!strcmp(request, "play") && game.phase != LESSON)
            start_response();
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
        char buffer[REPLY_SIZE];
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

    if (game.progress_expires && time(NULL) >= game.progress_expires)
        reset_progress();

    uint64_t audible = SoundPlayer_audible_frame();
    if (game.phase == FAILURE && audible >= game.section_end)
        game.phase = RESULT;
    if (game.phase == DEMONSTRATION && audible >= game.section_end)
        game.phase = READY;
    if (game.phase == COUNT_IN && audible >= game.backing_start)
        game.phase = RESPONSE;
    if (game.phase == RESPONSE && audible >= game.section_end)
        finish_response();

    if (game.phase == CALIBRATION && animal_talk_source.current_time >= game.calibration_end)
        game.phase = LOBBY;
    int word = displayed_word(audible);
    poll_requests();

    ws2811_led_t first = 0, second = 0;
    if (word >= 0)
    {
        const struct AnimalTalkWord* sign = &game.vocabulary.words[word];
        first = game.vocabulary.colours[sign->colours[0]].rgb;
        second = game.vocabulary.colours[sign->colours[1]].rgb;
    }
    else if (game.phase == CALIBRATION)
    {
        first = game.calibration_first;
        second = game.calibration_second;
    }
    else if (game.phase != SHOWING && game.phase != REVEAL && game.phase != WORD_PREVIEW)
    {
        unsigned int tag = SoundPlayer_audible_tag();
        if (tag > 0 && tag <= PLAYER_COUNT)
            first = second = rhythm_rgb((int)tag - 1);
    }
    if (first == game.shown_first && second == game.shown_second)
        return 0;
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
    if (game.context)
        zmq_ctx_term(game.context);
    if (game.owns_audio)
        SoundPlayer_destruct();
    memset(&game, 0, sizeof(game));
}


static int load_assets(void)
{
    static const char* const sound_paths[] =
    {
        "sound/animal_talk/c5.wav", "sound/animal_talk/g5.wav", "sound/animal_talk/tick.wav"
    };
    game.vocabulary_path = getenv("ANIMAL_TALK_VOCABULARY");
    if (!game.vocabulary_path || !*game.vocabulary_path)
        game.vocabulary_path = "animal_talk/vocabulary.ini";
    if (!AnimalTalk_load_vocabulary(game.vocabulary_path, &game.vocabulary) ||
        !AnimalTalk_load_rounds("animal_talk/rounds.ini", &game.rounds))
        return 0;

    game.owns_audio = 1;
    for (int i = 0; i <= TICK_SAMPLE; ++i)
    {
        game.sounds[i] = SoundPlayer_load_clip(sound_paths[i]);
        if (!game.sounds[i])
            return 0;
    }
    game.success_sound = SoundPlayer_load_clip("sound/level_cleared.wav");
    game.failure_sound = SoundPlayer_load_clip("sound/level_failed.wav");
    game.attention_sound = SoundPlayer_load_clip("sound/m3_tick.wav");
    if (!game.success_sound)
        game.success_sound = game.sounds[1];
    if (!game.failure_sound)
        game.failure_sound = game.sounds[0];
    if (!game.attention_sound)
        game.attention_sound = game.sounds[TICK_SAMPLE];

    for (int i = 0; i < game.vocabulary.word_count; ++i)
    {
        game.glosses[i] = SoundPlayer_load_clip(game.vocabulary.words[i].wav);
        if (!game.glosses[i])
            return 0;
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
        for (int i = 0; i < round->note_count; ++i)
        {
            const struct AnimalTalkNote* note = &round->notes[i];
            if (SoundPlayer_clip_frames(game.sounds[parts[note->player].sample]) < note->duration_frames)
            {
                fprintf(stderr, "Animal Talk config: round.%d note %d outlasts its %s sample\n",
                        round->number, i + 1, parts[note->player].note);
                return 0;
            }
        }
        printf("Animal Talk loaded round.%d for %d players from %s\n", round->number, round->player_count, round->backing);
    }
    return 1;
}

static void AnimalTalk_init(int n_leds, int time_speed, uint64_t now)
{
    BasicSource_init(&animal_talk_source, n_leds, time_speed, NULL, now);
    game.lead_player = -1;
    game.shown_first = (ws2811_led_t)-1;
    game.random = now ? now : 1;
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
        game.progress_expires = AnimalTalk_read_progress(game.progress_path, game.vocabulary_path,
                                                         &game.vocabulary, time(NULL));
        game.vocabulary_revision = now;
        game.ready = SoundPlayer_init(device && *device ? device : NULL, now);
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
