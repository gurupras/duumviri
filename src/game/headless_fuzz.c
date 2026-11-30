#include "headless_fuzz.h"

#include "building/building.h"
#include "building/construction.h"
#include "city/constants.h"
#include "core/random.h"
#include "core/time.h"
#include "figure/figure.h"
#include "figure/formation.h"
#include "game/command.h"
#include "game/file.h"
#include "game/file_io.h"
#include "game/resource.h"
#include "graphics/screen.h"
#include "graphics/window.h"
#include "input/hotkey.h"
#include "input/keyboard.h"
#include "input/mouse.h"
#include "map/building.h"
#include "map/grid.h"
#include "map/terrain.h"
#include "platform/renderer.h"
#include "window/advisors.h"
#include "window/building_info.h"
#include "window/city.h"
#include "window/config.h"
#include "window/donate_to_city.h"
#include "window/empire.h"
#include "window/epithets.h"
#include "window/gift_to_emperor.h"
#include "window/hold_festival.h"
#include "window/hold_games.h"
#include "window/labor_priority.h"
#include "window/message_dialog.h"
#include "window/message_list.h"
#include "window/military_menu.h"
#include "window/overlay_menu.h"
#include "window/pause_menu.h"
#include "window/race_bet.h"
#include "window/resource_settings.h"
#include "window/set_salary.h"
#include "window/trade_ledger.h"
#include "window/trade_opened.h"
#include "window/trade_prices.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_STARTS 400
#define MAX_FINDINGS 1000
#define MAX_FIGURE_STARTS 12
#define EVENTS_AWAY_FROM_START 60
#define EVENTS_PER_LOAD 500
#define HOVER_STEP 12 // smaller than any button
#define MAX_WINDOW_IDS 256

typedef enum {
    START_FUNCTION,
    START_ADVISOR,
    START_TILE,
    START_MILITARY
} start_type;

typedef struct {
    char name[48];
    start_type type;
    void (*show)(void);
    int advisor; // the advisor a window shown by a function returns to, or 0
    int value; // advisor, grid offset or formation id
} start_window;

typedef struct {
    int num_pieces;
    uint64_t piece[SAVEGAME_MAX_HASHED_PIECES];
    int line[SAVEGAME_MAX_HASHED_PIECES];
} state_sample;

typedef struct {
    int window;
    uint64_t pieces; // hash of the changed piece numbers
} finding;

static struct {
    start_window starts[MAX_STARTS];
    int num_starts;
    finding findings[MAX_FINDINGS];
    int num_findings;
    unsigned int random;
    time_millis now;
    int x;
    int y;
    char event[96];
    uint8_t hovered[MAX_WINDOW_IDS]; // windows already swept from this start
    int num_commands;
} data;

static void show_labor_priority(void)
{
    window_labor_priority_show(1);
}

static void show_hold_games(void)
{
    window_hold_games_show(1);
}

static void show_resource_settings(void)
{
    window_resource_settings_show(RESOURCE_WHEAT);
}

static void show_food_resource_settings(void)
{
    window_resource_settings_show(RESOURCE_VEGETABLES);
}

static void show_config(void)
{
    window_config_show(CONFIG_PAGE_GENERAL, 0, 1);
}

static void show_message_help(void)
{
    window_message_dialog_show(10, 0);
}

static void show_trade_prices(void)
{
    window_trade_prices_show(0, 0, 640, 480);
}

static void show_trade_opened(void)
{
    window_trade_opened_show(1);
}

static const struct {
    const char *name;
    void (*show)(void);
    int advisor; // the advisor the window is opened from, which it returns to, or 0
} FUNCTION_STARTS[] = {
    { "city", window_city_show },
    { "salary", window_set_salary_show, ADVISOR_IMPERIAL },
    { "donation", window_donate_to_city_show, ADVISOR_IMPERIAL },
    { "gift", window_gift_to_emperor_show, ADVISOR_IMPERIAL },
    { "festival", window_hold_festival_show, ADVISOR_ENTERTAINMENT },
    { "games", show_hold_games, ADVISOR_ENTERTAINMENT },
    { "race bet", window_race_bet_show, ADVISOR_ENTERTAINMENT },
    { "labor priority", show_labor_priority, ADVISOR_LABOR },
    { "message list", window_message_list_show },
    { "message dialog", show_message_help },
    { "overlay menu", window_overlay_menu_show },
    { "military menu", window_military_menu_show },
    { "empire map", window_empire_show },
    { "trade prices", show_trade_prices, ADVISOR_TRADE },
    { "trade opened", show_trade_opened, ADVISOR_TRADE },
    { "resource settings", show_resource_settings, ADVISOR_TRADE },
    { "food resource settings", show_food_resource_settings, ADVISOR_TRADE },
    { "trade ledger", window_trade_ledger_show },
    { "epithets", window_epithets_show, ADVISOR_RELIGION },
    { "pause menu", window_pause_menu_show },
    { "config", show_config },
};

#define ARRAY_COUNT(array) ((int) (sizeof(array) / sizeof((array)[0])))

static int random_below(int limit)
{
    data.random = data.random * 1103515245u + 12345u;
    return limit > 0 ? (int) ((data.random >> 8) % (unsigned int) limit) : 0;
}

static start_window *add_start(start_type type, int value, const char *name, int number)
{
    if (data.num_starts >= MAX_STARTS) {
        return 0;
    }
    start_window *start = &data.starts[data.num_starts++];
    start->type = type;
    start->value = value;
    if (number >= 0) {
        snprintf(start->name, sizeof(start->name), "%s %d", name, number);
    } else {
        snprintf(start->name, sizeof(start->name), "%s", name);
    }
    return start;
}

// The windows to start from depend on what the loaded city contains
static void collect_starts(void)
{
    data.num_starts = 0;
    for (int i = 0; i < ARRAY_COUNT(FUNCTION_STARTS); i++) {
        start_window *start = add_start(START_FUNCTION, 0, FUNCTION_STARTS[i].name, -1);
        start->show = FUNCTION_STARTS[i].show;
        start->advisor = FUNCTION_STARTS[i].advisor;
    }
    for (int advisor = ADVISOR_LABOR; advisor <= ADVISOR_CHIEF; advisor++) {
        add_start(START_ADVISOR, advisor, "advisor", advisor);
    }
    for (building_type type = BUILDING_NONE + 1; type < BUILDING_TYPE_MAX; type++) {
        for (const building *b = building_first_of_type(type); b; b = b->next_of_type) {
            if (b->state == BUILDING_STATE_IN_USE) {
                add_start(START_TILE, b->grid_offset, "building", type);
                break;
            }
        }
    }
    static const int TERRAIN[] = { TERRAIN_ROAD, TERRAIN_WATER, TERRAIN_TREE, TERRAIN_RUBBLE,
        TERRAIN_AQUEDUCT, TERRAIN_WALL, TERRAIN_ROCK, TERRAIN_GARDEN };
    for (int t = 0; t < ARRAY_COUNT(TERRAIN); t++) {
        for (int offset = 0; offset < GRID_SIZE * GRID_SIZE; offset++) {
            if (map_grid_is_valid_offset(offset) && map_terrain_is(offset, TERRAIN[t]) && !map_building_at(offset)) {
                add_start(START_TILE, offset, "terrain", TERRAIN[t]);
                break;
            }
        }
    }
    static uint8_t seen[256];
    memset(seen, 0, sizeof(seen));
    int figures = 0;
    for (unsigned int i = 1; i < (unsigned int) figure_count() && figures < MAX_FIGURE_STARTS; i++) {
        const figure *f = figure_get(i);
        if (f->state == FIGURE_STATE_ALIVE && !seen[f->type & 0xff]) {
            seen[f->type & 0xff] = 1;
            add_start(START_TILE, f->grid_offset, "figure", f->type);
            figures++;
        }
    }
    for (int i = 1; i < formation_count(); i++) {
        const formation *m = formation_get(i);
        if (m->in_use == 1 && m->is_legion) {
            add_start(START_MILITARY, i, "legion", i);
        }
    }
}

static void show_start(const start_window *start)
{
    window_city_show();
    switch (start->type) {
        case START_FUNCTION:
            if (start->advisor) {
                window_advisors_show_advisor(start->advisor);
            }
            start->show();
            break;
        case START_ADVISOR:
            window_advisors_show_advisor(start->value);
            break;
        case START_TILE:
            window_building_info_show(start->value);
            break;
        case START_MILITARY:
            window_city_military_show(start->value);
            break;
    }
}

static void take_sample(state_sample *sample)
{
    sample->num_pieces = game_file_io_hash_state(sample->piece, sample->line);
}

static void discard_command(const game_command *command)
{
    data.num_commands++;
    if (data.event[0] && strlen(data.event) < sizeof(data.event) - 16) {
        size_t length = strlen(data.event);
        snprintf(data.event + length, sizeof(data.event) - length, " [command %d]", (int) command->type);
    }
}

static void frame(int millis)
{
    data.now += millis;
    time_set_millis(data.now);
    window_draw(0);
    platform_renderer_render(); // unshown drawing piles up in the renderer
    // nothing is ever built: construction is tested on its own
    if (building_construction_type() != BUILDING_NONE) {
        building_construction_cancel();
        building_construction_clear_type();
        window_request_refresh();
    }
}

static void move_to(int x, int y)
{
    data.x = x;
    data.y = y;
    mouse_set_position(x, y);
}

static void move_randomly(void)
{
    if (random_below(4) == 0) { // stay close, to move within one widget
        move_to(data.x + random_below(61) - 30, data.y + random_below(61) - 30);
    } else {
        move_to(random_below(screen_width()), random_below(screen_height()));
    }
}

static void set_button(int button, int down)
{
    if (button == 0) {
        mouse_set_left_down(down);
    } else if (button == 1) {
        mouse_set_right_down(down);
    } else {
        mouse_set_middle_down(down);
    }
}

static void click(int button)
{
    set_button(button, 1);
    frame(20);
    set_button(button, 0);
    frame(20);
}

static void press_key(key_type key, key_modifier_type modifiers)
{
    // as the platform's key handler does
    switch (key) {
        case KEY_TYPE_ENTER: keyboard_return(); break;
        case KEY_TYPE_BACKSPACE: keyboard_backspace(); break;
        case KEY_TYPE_DELETE: keyboard_delete(); break;
        case KEY_TYPE_LEFT: keyboard_left(); break;
        case KEY_TYPE_RIGHT: keyboard_right(); break;
        case KEY_TYPE_HOME: keyboard_home(); break;
        case KEY_TYPE_END: keyboard_end(); break;
        default: break;
    }
    if (keyboard_is_capturing() && key != KEY_TYPE_ENTER && key != KEY_TYPE_ESCAPE &&
        key != KEY_TYPE_DELETE && key != KEY_TYPE_BACKSPACE) {
        char text[2] = { (char) ('0' + random_below(10)), 0 };
        keyboard_text(text);
        return;
    }
    hotkey_key_pressed(key, modifiers, 0);
    frame(20);
    hotkey_key_released(key, modifiers);
}

static void run_event(void)
{
    int choice = random_below(100);
    data.event[0] = 0;
    if (choice < 25) {
        move_randomly();
        snprintf(data.event, sizeof(data.event), "hover %d,%d", data.x, data.y);
        frame(30);
    } else if (choice < 64) {
        move_randomly();
        int button = choice < 55 ? 0 : choice < 62 ? 1 : 2;
        snprintf(data.event, sizeof(data.event), "click %d at %d,%d", button, data.x, data.y);
        frame(30);
        click(button);
    } else if (choice < 69) {
        move_randomly();
        snprintf(data.event, sizeof(data.event), "double click at %d,%d", data.x, data.y);
        frame(30);
        click(0);
        click(0);
    } else if (choice < 77) {
        move_randomly();
        int button = random_below(4) ? 0 : 1;
        int x = data.x, y = data.y;
        frame(30);
        set_button(button, 1);
        frame(20);
        for (int i = 0; i < 4; i++) {
            move_to(data.x + random_below(121) - 60, data.y + random_below(121) - 60);
            frame(40);
        }
        snprintf(data.event, sizeof(data.event), "drag %d from %d,%d to %d,%d", button, x, y, data.x, data.y);
        set_button(button, 0);
        frame(20);
    } else if (choice < 81) {
        move_randomly();
        snprintf(data.event, sizeof(data.event), "hold at %d,%d", data.x, data.y);
        frame(30);
        set_button(0, 1);
        for (int i = 0; i < 10; i++) {
            frame(200);
        }
        set_button(0, 0);
        frame(20);
    } else if (choice < 88) {
        move_randomly();
        int down = random_below(2);
        snprintf(data.event, sizeof(data.event), "scroll %s at %d,%d", down ? "down" : "up", data.x, data.y);
        frame(30);
        mouse_set_scroll(down ? SCROLL_DOWN : SCROLL_UP);
        frame(20);
    } else if (choice < 98) {
        key_type key = KEY_TYPE_A + random_below(KEY_TYPE_MOUSE_BUTTON_5 - KEY_TYPE_A + 1);
        static const key_modifier_type MODIFIERS[] = { KEY_MOD_NONE, KEY_MOD_NONE, KEY_MOD_NONE,
            KEY_MOD_NONE, KEY_MOD_SHIFT, KEY_MOD_CTRL, KEY_MOD_ALT };
        key_modifier_type modifiers = MODIFIERS[random_below(ARRAY_COUNT(MODIFIERS))];
        snprintf(data.event, sizeof(data.event), "key %d modifiers %d at %d,%d", key, modifiers, data.x, data.y);
        press_key(key, modifiers);
        frame(20);
    } else { // long enough for tooltips and delayed effects
        snprintf(data.event, sizeof(data.event), "wait at %d,%d", data.x, data.y);
        for (int i = 0; i < 10; i++) {
            frame(300);
        }
    }
}

// Windows that load, start or edit a game, which only the host will do
static int is_excluded_window(window_id id)
{
    return id == WINDOW_LOGO || id == WINDOW_MAIN_MENU || id == WINDOW_FILE_DIALOG ||
        id == WINDOW_SELECT_CAMPAIGN || id == WINDOW_MISSION_LIST || id == WINDOW_CCK_SELECTION ||
        (id >= WINDOW_INTRO_VIDEO && id <= WINDOW_MISSION_END) ||
        (id >= WINDOW_EDITOR_MAP && id <= WINDOW_EDITOR_COMPOSE_FIGURE_CATEGORY) ||
        id == WINDOW_ASSET_PREVIEWER || id == WINDOW_USER_PATH_SETUP;
}

static int load(const headless_fuzz_options *options)
{
    random_set_next_game_seed(options->game_seed);
    if (game_file_load_saved_game(options->save_file) != FILE_LOAD_SUCCESS) {
        fprintf(stderr, "headless: unable to load %s\n", options->save_file);
        return 0;
    }
    return 1;
}

// Reports a change once for each window and set of changed pieces
static void report_change(const start_window *start, int number, window_id from,
    const state_sample *before, const state_sample *after)
{
    uint64_t pieces = UINT64_C(14695981039346656037);
    for (int i = 0; i < before->num_pieces; i++) {
        if (before->piece[i] != after->piece[i]) {
            pieces = (pieces ^ (uint64_t) i) * UINT64_C(1099511628211);
        }
    }
    for (int i = 0; i < data.num_findings; i++) {
        if (data.findings[i].window == (int) from && data.findings[i].pieces == pieces) {
            return;
        }
    }
    if (data.num_findings < MAX_FINDINGS) {
        data.findings[data.num_findings].window = from;
        data.findings[data.num_findings].pieces = pieces;
        data.num_findings++;
    }
    printf("FINDING start \"%s\" event %d: %s, window %d to %d, pieces created at file_io.c lines:",
        start->name, number, data.event, (int) from, (int) window_get_id());
    for (int i = 0; i < before->num_pieces; i++) {
        if (before->piece[i] != after->piece[i]) {
            printf(" %d", before->line[i]);
        }
    }
    printf("\n");
    fflush(stdout);
}

// Rests the mouse all over the window, long enough for tooltips, since random input only visits a few spots
static void hover_over_window(const start_window *start, int number, state_sample *before)
{
    static state_sample after;
    window_id id = window_get_id();
    if ((int) id >= MAX_WINDOW_IDS || data.hovered[id] || is_excluded_window(id)) {
        return;
    }
    data.hovered[id] = 1;
    int old_x = data.x, old_y = data.y;
    for (int y = HOVER_STEP / 2; y < screen_height(); y += HOVER_STEP) {
        int commands = data.num_commands;
        snprintf(data.event, sizeof(data.event), "hover along y %d", y);
        for (int x = HOVER_STEP / 2; x < screen_width(); x += HOVER_STEP) {
            move_to(x, y);
            frame(30);
            frame(1000);
        }
        take_sample(&after);
        // a command given without a click would change the shared city just the same
        if (data.num_commands != commands ||
            memcmp(before->piece, after.piece, sizeof(uint64_t) * before->num_pieces)) {
            report_change(start, number, id, before, &after);
            *before = after;
        }
    }
    move_to(old_x, old_y);
}

static int fuzz_start(const headless_fuzz_options *options, const start_window *start, int index)
{
    static state_sample before, after;
    window_id start_id = WINDOW_LOGO;
    int away = 0;
    int since_load = EVENTS_PER_LOAD;
    int must_show = 1;
    data.random = options->seed * 2654435761u + (unsigned int) index;
    data.now = 0;
    memset(data.hovered, 0, sizeof(data.hovered));
    // every window leads back to the city, which takes long to sweep and has a start of its own
    data.hovered[WINDOW_CITY] = start->type != START_FUNCTION || start->show != window_city_show;
    srand(options->seed);
    printf("START %s\n", start->name);
    fflush(stdout);
    for (int number = 0; number < options->events; number++) {
        if (since_load >= EVENTS_PER_LOAD) {
            if (!load(options)) {
                return 0;
            }
            since_load = 0;
            must_show = 1;
        }
        if (must_show) {
            time_set_millis(data.now);
            show_start(start);
            frame(100);
            start_id = window_get_id();
            take_sample(&before);
            away = 0;
            must_show = 0;
        }
        hover_over_window(start, number, &before);
        window_id from = window_get_id();
        run_event();
        if (options->trace) {
            printf("EVENT %d window %d to %d: %s\n", number, (int) from, (int) window_get_id(), data.event);
            fflush(stdout);
        }
        since_load++;
        take_sample(&after);
        if (memcmp(before.piece, after.piece, sizeof(uint64_t) * before.num_pieces)) {
            report_change(start, number, from, &before, &after);
            before = after;
        }
        away = window_get_id() == start_id ? 0 : away + 1;
        if (is_excluded_window(window_get_id())) {
            since_load = EVENTS_PER_LOAD;
        } else if (away >= EVENTS_AWAY_FROM_START) {
            must_show = 1;
        }
    }
    return 1;
}

int game_headless_fuzz(const headless_fuzz_options *options)
{
    if (!load(options)) {
        return 2;
    }
    collect_starts();
    game_command_set_handler(discard_command);
    int started = 0;
    for (int i = 0; i < data.num_starts; i++) {
        if (options->window && strcmp(options->window, data.starts[i].name)) {
            continue;
        }
        started++;
        if (!fuzz_start(options, &data.starts[i], i)) {
            return 2;
        }
    }
    game_command_set_handler(0);
    printf("headless: %d kinds of change from %d starting windows\n", data.num_findings, started);
    fflush(stdout);
    if (!started) {
        return 2;
    }
    return data.num_findings ? 1 : 0;
}
