#include "headless_round_trip.h"

#include "core/buffer.h"
#include "core/file.h"
#include "core/string.h"
#include "game/file.h"
#include "game/save_version.h"
#include "scenario/event/controller.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROUNDS 5
#define ARRAY_HEADER_COUNT_OFFSET 8

enum {
    PIECE_EVENTS,
    PIECE_CONDITIONS,
    PIECE_ACTIONS,
    PIECE_FORMULAS,
    PIECE_TEXTS,
    PIECE_MAX
};

static const char *PIECE_NAMES[PIECE_MAX] = { "events", "conditions", "actions", "formulas", "texts" };

typedef struct {
    buffer piece[PIECE_MAX];
} events_state;

static void take_state(events_state *state)
{
    memset(state, 0, sizeof(events_state));
    scenario_events_save_state(&state->piece[PIECE_EVENTS], &state->piece[PIECE_CONDITIONS],
        &state->piece[PIECE_ACTIONS], &state->piece[PIECE_FORMULAS], &state->piece[PIECE_TEXTS]);
}

static void free_state(events_state *state)
{
    for (int i = 0; i < PIECE_MAX; i++) {
        free(state->piece[i].data);
        state->piece[i].data = 0;
    }
}

// as written in the file, which counts the unused entry 0
static unsigned int saved_count(events_state *state, int piece)
{
    buffer_set(&state->piece[piece], ARRAY_HEADER_COUNT_OFFSET);
    return buffer_read_u32(&state->piece[piece]);
}

static int compare_states(const events_state *expected, events_state *actual, const char *label)
{
    int same = 1;
    for (int i = 0; i < PIECE_MAX; i++) {
        const buffer *a = &expected->piece[i];
        const buffer *b = &actual->piece[i];
        if (a->size != b->size || memcmp(a->data, b->data, a->size)) {
            printf("ROUNDTRIP %s: FAILED, %s differ, %d bytes became %d\n",
                label, PIECE_NAMES[i], (int) a->size, (int) b->size);
            same = 0;
        }
    }
    return same;
}

static int run_rounds(const char *save_file, const char *label)
{
    events_state first, next;
    take_state(&first);
    printf("ROUNDTRIP %s: %u formulas, %u texts\n", label,
        saved_count(&first, PIECE_FORMULAS), saved_count(&first, PIECE_TEXTS));
    int result = 0;
    for (int round = 1; round <= ROUNDS && !result; round++) {
        if (!game_file_write_saved_game(save_file) || game_file_load_saved_game(save_file) != FILE_LOAD_SUCCESS) {
            printf("ROUNDTRIP %s: FAILED to save and load\n", label);
            result = 2;
            break;
        }
        take_state(&next);
        if (!compare_states(&first, &next, label)) {
            printf("ROUNDTRIP %s: round %d has %u formulas, %u texts\n", label, round,
                saved_count(&next, PIECE_FORMULAS), saved_count(&next, PIECE_TEXTS));
            result = 1;
        }
        free_state(&next);
    }
    free_state(&first);
    return result;
}

// Development versions counted only the entries they wrote, which then filled every slot
static int load_filled_slots(void)
{
    events_state expected, filled, loaded;
    take_state(&expected);
    take_state(&filled);
    for (int piece = PIECE_FORMULAS; piece <= PIECE_TEXTS; piece++) {
        unsigned int count = saved_count(&filled, piece);
        buffer_set(&filled.piece[piece], ARRAY_HEADER_COUNT_OFFSET);
        buffer_write_u32(&filled.piece[piece], count - 1);
    }
    scenario_events_load_state(&filled.piece[PIECE_EVENTS], &filled.piece[PIECE_CONDITIONS],
        &filled.piece[PIECE_ACTIONS], &filled.piece[PIECE_FORMULAS], &filled.piece[PIECE_TEXTS],
        SCENARIO_CURRENT_VERSION);
    take_state(&loaded);
    int result = !compare_states(&expected, &loaded, "filled slots");
    free_state(&expected);
    free_state(&filled);
    free_state(&loaded);
    return result;
}

static int has_text(unsigned int id, const char *text)
{
    const uint8_t *found = scenario_text_get_text(id);
    return found && string_equals(found, string_from_ascii(text));
}

int game_headless_round_trip(const char *save_file)
{
    int result = run_rounds(save_file, "as loaded");
    if (!result) {
        unsigned int sum = scenario_formula_add((const uint8_t *) "1+2", 0, 100);
        unsigned int range = scenario_formula_add((const uint8_t *) "{3,7}", 0, 100);
        unsigned int first = scenario_text_get_new(string_from_ascii("first"));
        unsigned int empty = scenario_text_get_new(string_from_ascii(""));
        unsigned int last = scenario_text_get_new(string_from_ascii("last"));
        result = run_rounds(save_file, "with more");
        if (!result && (!has_text(first, "first") || !has_text(empty, "") || !has_text(last, "last") ||
            strcmp((const char *) scenario_formula_get(sum)->formatted_calculation, "1+2") ||
            strcmp((const char *) scenario_formula_get(range)->formatted_calculation, "{3,7}"))) {
            printf("ROUNDTRIP with more: FAILED, an added formula or text was lost\n");
            result = 1;
        }
    }
    if (!result) {
        result = load_filled_slots();
    }
    file_remove(save_file);
    printf("ROUNDTRIP %s\n", result ? "failed" : "passed");
    fflush(stdout);
    return result;
}
