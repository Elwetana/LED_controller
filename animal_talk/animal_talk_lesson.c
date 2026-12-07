#include <string.h>

#include "animal_talk_lesson.h"

enum
{
    MAX_PADS = ANIMAL_TALK_MAX_PLAYERS * ANIMAL_TALK_PADS_PER_PLAYER,
    SHARED_PITCH_MASKS = 1 << (ANIMAL_TALK_MAX_PLAYERS / 2)
};

struct LessonMelody
{
    int player_count;
    int palette_size;
    int pitch_count;
    int pitches[MAX_PADS];
    int occurrences[MAX_PADS];
    int first_note[MAX_PADS];
    int note_count;
    int notes[ANIMAL_TALK_MAX_NOTES];
};

struct PadPlan
{
    int count;
    int pitches[MAX_PADS];
    int colours[MAX_PADS];
    int notes[ANIMAL_TALK_MAX_NOTES];
};

struct ColourSearch
{
    const struct LessonMelody* melody;
    struct PadPlan* pads;
    const int* second_pad;
    unsigned int neighbours[MAX_PADS];
    int order[MAX_PADS];
    int sizes[MAX_PADS];
    int limit;
};

static void link_pads(struct ColourSearch* search, int first, int second)
{
    if (first != second)
    {
        search->neighbours[first] |= 1U << second;
        search->neighbours[second] |= 1U << first;
    }
}

/* If regular alternation fails, keep it as the first choice at each occurrence.
 * Remember failed prefixes by which shared pads have played and who played last.
 */
static int assign_shared_occurrences(const struct ColourSearch* search, int note, int used_second, int previous,
                                     unsigned char failed[ANIMAL_TALK_MAX_NOTES][SHARED_PITCH_MASKS][2])
{
    const struct LessonMelody* melody = search->melody;
    struct PadPlan* pads = search->pads;
    if (note == melody->note_count)
        return used_second == (1 << (pads->count - melody->pitch_count)) - 1;

    int previous_second = previous >= melody->pitch_count;
    if (failed[note][used_second][previous_second])
        return 0;

    int pitch = melody->notes[note];
    int second = search->second_pad[pitch];
    int preferred = pads->notes[note];
    int choices[] = {preferred, preferred == pitch ? second : pitch};
    int count = second < 0 || note == melody->first_note[pitch] ? 1 : 2;
    for (int i = 0; i < count; ++i)
    {
        int pad = choices[i];
        if (note > 0 && melody->notes[note - 1] != pitch && pads->colours[previous] == pads->colours[pad])
            continue;
        int used = used_second;
        if (pad == second)
            used |= 1 << (second - melody->pitch_count);
        if (assign_shared_occurrences(search, note + 1, used, pad, failed))
        {
            pads->notes[note] = pad;
            return 1;
        }
    }

    failed[note][used_second][previous_second] = 1;
    return 0;
}

static int choose_colours(struct ColourSearch* search, int depth, int used)
{
    struct PadPlan* pads = search->pads;
    if (depth == pads->count)
    {
        if (!search->second_pad)
            return 1;
        unsigned char failed[ANIMAL_TALK_MAX_NOTES][SHARED_PITCH_MASKS][2] = {0};
        return assign_shared_occurrences(search, 0, 0, -1, failed);
    }

    int pad = search->order[depth];
    unsigned int blocked = 0;
    for (int j = 0; j < depth; ++j)
    {
        int other = search->order[j];
        if (search->neighbours[pad] & (1U << other))
            blocked |= 1U << pads->colours[other];
    }

    /* Unused colours are interchangeable. For a split, each colour class
     * must fit on one pad per player so we can pair different colours.
     */
    for (int colour = 0; colour < search->limit && colour <= used; ++colour)
    {
        if ((blocked & (1U << colour)) || search->sizes[colour] == search->melody->player_count)
            continue;
        pads->colours[pad] = colour;
        ++search->sizes[colour];
        if (choose_colours(search, depth + 1, used + (colour == used)))
            return 1;
        --search->sizes[colour];
    }
    return 0;
}

static int colour_pads(const struct LessonMelody* melody, struct PadPlan* pads,
                       const int second_pad[MAX_PADS], int flexible)
{
    struct ColourSearch search = { .melody = melody, .pads = pads, .second_pad = flexible ? second_pad : NULL };
    for (int i = 0; i < melody->pitch_count; ++i)
        if (second_pad[i] >= 0)
            link_pads(&search, i, second_pad[i]);

    for (int i = 1; i < melody->note_count; ++i)
    {
        if (flexible && (second_pad[melody->notes[i - 1]] >= 0 || second_pad[melody->notes[i]] >= 0))
            continue;
        link_pads(&search, pads->notes[i - 1], pads->notes[i]);
    }

    int degree[MAX_PADS] = {0};
    for (int i = 0; i < pads->count; ++i)
    {
        for (int j = 0; j < pads->count; ++j)
            degree[i] += (search.neighbours[i] & (1U << j)) != 0;
        int j = i;
        while (j > 0 && degree[search.order[j - 1]] < degree[i])
        {
            search.order[j] = search.order[j - 1];
            --j;
        }
        search.order[j] = i;
    }

    for (search.limit = 1; search.limit <= melody->palette_size && search.limit <= pads->count; ++search.limit)
        if (choose_colours(&search, 0, 0))
            return 1;
    return 0;
}

static int plan_pads(const struct LessonMelody* melody, unsigned int shared, struct PadPlan* pads)
{
    pads->count = melody->pitch_count;
    int second[MAX_PADS];
    for (int i = 0; i < melody->pitch_count; ++i)
    {
        pads->pitches[i] = melody->pitches[i];
        second[i] = -1;
        if (shared & (1U << i))
        {
            second[i] = pads->count++;
            pads->pitches[second[i]] = melody->pitches[i];
        }
    }

    int occurrences[MAX_PADS] = {0};
    for (int i = 0; i < melody->note_count; ++i)
    {
        int pitch = melody->notes[i];
        pads->notes[i] = second[pitch] >= 0 && occurrences[pitch]++ % 2 ? second[pitch] : pitch;
    }
    return colour_pads(melody, pads, second, 0) || (shared && colour_pads(melody, pads, second, 1));
}

static int choose_shared_pitches(const struct LessonMelody* melody, const int* candidates, int count,
                                 int needed, unsigned int shared, struct PadPlan* pads)
{
    if (!needed)
        return plan_pads(melody, shared, pads);

    for (int i = 0; i <= count - needed; ++i)
        if (choose_shared_pitches(melody, candidates + i + 1, count - i - 1, needed - 1,
                                  shared | (1U << candidates[i]), pads))
            return 1;
    return 0;
}

static void assign_players(const struct LessonMelody* melody, const struct PadPlan* plan,
                           struct AnimalTalkLesson* lesson)
{
    int order[MAX_PADS];
    for (int i = 0; i < plan->count; ++i)
    {
        int j = i;
        /* With split pads, grouping by colour puts matching colours in
         * blocks of at most player_count. Pads that far apart can pair.
         */
        while (j > 0 && plan->count > melody->player_count && plan->colours[order[j - 1]] > plan->colours[i])
        {
            order[j] = order[j - 1];
            --j;
        }
        order[j] = i;
    }

    memset(lesson, 0, sizeof(*lesson));
    struct AnimalTalkAssignedNote locations[MAX_PADS];
    for (int i = 0; i < plan->count; ++i)
    {
        int player = i % melody->player_count;
        int pad = order[i];
        struct AnimalTalkPads* player_pads = &lesson->players[player];
        locations[pad] = (struct AnimalTalkAssignedNote){player, player_pads->count};
        player_pads->entries[player_pads->count++] = (struct AnimalTalkPad){plan->pitches[pad], plan->colours[pad]};
    }
    for (int i = 0; i < melody->note_count; ++i)
        lesson->notes[i] = locations[plan->notes[i]];
}

int AnimalTalk_assign_pads(const struct AnimalTalkRound* round, int players, int colours,
                           struct AnimalTalkLesson* lesson)
{
    if (players < 2 || players > ANIMAL_TALK_MAX_PLAYERS || colours < 1 || round->note_count < players)
        return 0;

    struct LessonMelody melody = { .player_count = players, .palette_size = colours, .note_count = round->note_count };
    for (int i = 0; i < round->note_count; ++i)
    {
        int pitch = round->notes[i].pitch;
        int index = 0;
        while (index < melody.pitch_count && melody.pitches[index] != pitch)
            ++index;
        if (index == melody.pitch_count)
        {
            if (index == players * ANIMAL_TALK_PADS_PER_PLAYER)
                return 0;
            melody.pitches[melody.pitch_count++] = pitch;
            melody.first_note[index] = i;
        }
        ++melody.occurrences[index];
        melody.notes[i] = index;
    }

    if (melody.pitch_count * 2 < players)
        return 0;

    int candidates[MAX_PADS], count = 0;
    for (int i = 0; i < melody.pitch_count; ++i)
    {
        if (melody.occurrences[i] < 2)
            continue;
        int j = count++;
        while (j > 0 && melody.occurrences[candidates[j - 1]] < melody.occurrences[i])
        {
            candidates[j] = candidates[j - 1];
            --j;
        }
        candidates[j] = i;
    }

    int needed = players > melody.pitch_count ? players - melody.pitch_count : 0;
    struct PadPlan pads;
    if (!choose_shared_pitches(&melody, candidates, count, needed, 0, &pads))
        return 0;

    assign_players(&melody, &pads, lesson);
    return 1;
}
