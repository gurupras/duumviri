#include "headless.h"

#include "building/building.h"
#include "city/constants.h"
#include "city/trade_policy.h"
#include "building/construction.h"
#include "city/view.h"
#include "core/config.h"
#include "core/direction.h"
#include "core/random.h"
#include "core/time.h"
#include "game/animation.h"
#include "game/command.h"
#include "game/file.h"
#include "game/file_io.h"
#include "game/headless_fixtures.h"
#include "game/headless_fuzz.h"
#include "game/headless_preview.h"
#include "game/headless_round_trip.h"
#include "game/headless_scenario.h"
#include "game/headless_view_state.h"
#include "game/orientation.h"
#include "game/resource.h"
#include "game/settings.h"
#include "game/tick.h"
#include "graphics/renderer.h"
#include "graphics/screen.h"
#include "graphics/window.h"
#include "platform/renderer.h"
#include "window/advisors.h"
#include "window/building_info.h"
#include "window/city.h"
#include "window/donate_to_city.h"
#include "window/empire.h"
#include "window/gift_to_emperor.h"
#include "window/hold_festival.h"
#include "window/hold_games.h"
#include "window/labor_priority.h"
#include "window/message_list.h"
#include "window/overlay_menu.h"
#include "window/race_bet.h"
#include "window/resource_settings.h"
#include "window/set_salary.h"
#include "window/trade_ledger.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int num_pieces;
    uint64_t piece[SAVEGAME_MAX_HASHED_PIECES];
    int line[SAVEGAME_MAX_HASHED_PIECES];
} state_sample;

// Choices a governor might make. Some are refused by some cities, for example for lack of money.
static const game_command SCRIPT[] = {
    { GAME_COMMAND_SET_TAX_RATE, { 9 } },
    { GAME_COMMAND_SET_WAGES, { 38 } },
    { GAME_COMMAND_SET_LABOR_PRIORITY, { 1, 1 } },
    { GAME_COMMAND_SET_SALARY_RANK, { 0 } },
    { GAME_COMMAND_DONATE_TO_CITY, { 100 } },
    { GAME_COMMAND_SEND_GIFT, { 0 } },
    { GAME_COMMAND_HOLD_FESTIVAL, { 2, 1 } },
    { GAME_COMMAND_SET_LABOR_PRIORITY, { 4, 1 } },
    { GAME_COMMAND_SET_TAX_RATE, { 6 } },
    { GAME_COMMAND_SET_LABOR_PRIORITY, { 1, 0 } },
    { GAME_COMMAND_REFRESH_CITY_FIGURES },
    { GAME_COMMAND_REFRESH_ADVISOR, { ADVISOR_HOUSING } },
    { GAME_COMMAND_SORT_MESSAGES },
    { GAME_COMMAND_SET_STOCKPILED, { RESOURCE_WHEAT, 1 } },
    { GAME_COMMAND_SET_INDUSTRY_MOTHBALLED, { RESOURCE_TIMBER, 1 } },
    { GAME_COMMAND_SET_IMPORTING, { RESOURCE_OLIVES, 1 } },
    { GAME_COMMAND_SET_EXPORTING, { RESOURCE_TIMBER, 1 } },
    { GAME_COMMAND_SET_IMPORT_OVER, { RESOURCE_OLIVES, 8 } },
    { GAME_COMMAND_SET_EXPORT_OVER, { RESOURCE_TIMBER, 4 } },
    { GAME_COMMAND_SET_TRADE_POLICY, { LAND_TRADE_POLICY, TRADE_POLICY_1 } },
    { GAME_COMMAND_OPEN_TRADE_ROUTE, { 1 } },
    { GAME_COMMAND_OPEN_TRADE_ROUTE, { 2 } },
    { GAME_COMMAND_OPEN_TRADE_ROUTE, { 3 } },
    // routes opened above may allow trade that was refused before
    { GAME_COMMAND_SET_IMPORTING, { RESOURCE_TIMBER, 1 } },
    { GAME_COMMAND_SET_IMPORTING, { RESOURCE_IRON, 1 } },
    { GAME_COMMAND_SET_EXPORTING, { RESOURCE_WHEAT, 1 } },
    { GAME_COMMAND_SET_EXPORTING, { RESOURCE_CLAY, 1 } },
    { GAME_COMMAND_SET_STOCKPILED, { RESOURCE_WHEAT, 0 } },
    { GAME_COMMAND_SET_INDUSTRY_MOTHBALLED, { RESOURCE_TIMBER, 0 } },
    { GAME_COMMAND_DISPATCH_REQUEST, { 0 } },
    { GAME_COMMAND_DISPATCH_REQUEST, { 1 } },
    { GAME_COMMAND_DISPATCH_REQUEST, { 2 } },
    { GAME_COMMAND_SET_EMPIRE_SERVICE, { 1, 1 } },
    { GAME_COMMAND_SET_EMPIRE_SERVICE, { 2, 1 } },
    { GAME_COMMAND_DISPATCH_TROOPS },
    { GAME_COMMAND_SET_EMPIRE_SERVICE, { 1, 0 } },
    { GAME_COMMAND_MARK_MESSAGE_READ, { 1 } },
    { GAME_COMMAND_DELETE_MESSAGE, { 2 } },
    { GAME_COMMAND_DELETE_MESSAGES, { GAME_COMMAND_MESSAGES_READ } },
    { GAME_COMMAND_DELETE_MESSAGES, { GAME_COMMAND_MESSAGES_COMMON } },
};

static const game_command INVALID[] = {
    { -1 },
    { GAME_COMMAND_MAX },
    { GAME_COMMAND_SET_TAX_RATE, { -1 } },
    { GAME_COMMAND_SET_TAX_RATE, { 26 } },
    { GAME_COMMAND_SET_WAGES, { -1 } },
    { GAME_COMMAND_SET_WAGES, { 101 } },
    { GAME_COMMAND_SET_LABOR_PRIORITY, { -1, 1 } },
    { GAME_COMMAND_SET_LABOR_PRIORITY, { 9, 1 } },
    { GAME_COMMAND_SET_LABOR_PRIORITY, { 0, -1 } },
    { GAME_COMMAND_SET_LABOR_PRIORITY, { 0, 10 } },
    { GAME_COMMAND_SET_SALARY_RANK, { -1 } },
    { GAME_COMMAND_SET_SALARY_RANK, { 11 } },
    { GAME_COMMAND_DONATE_TO_CITY, { -1 } },
    { GAME_COMMAND_SEND_GIFT, { -1 } },
    { GAME_COMMAND_SEND_GIFT, { 3 } },
    { GAME_COMMAND_HOLD_FESTIVAL, { -1, 1 } },
    { GAME_COMMAND_HOLD_FESTIVAL, { 5, 1 } },
    { GAME_COMMAND_HOLD_FESTIVAL, { 0, 0 } },
    { GAME_COMMAND_HOLD_FESTIVAL, { 0, 4 } },
    { GAME_COMMAND_REFRESH_ADVISOR, { -1 } },
    { GAME_COMMAND_CHECK_DEPOT_ORDER, { -1 } },
    { GAME_COMMAND_CHECK_DEPOT_ORDER, { 0 } },
    { GAME_COMMAND_CHECK_DEPOT_ORDER, { 1000000 } },
    { GAME_COMMAND_SET_STOCKPILED, { RESOURCE_NONE, 1 } },
    { GAME_COMMAND_SET_STOCKPILED, { RESOURCE_MAX, 1 } },
    { GAME_COMMAND_SET_STOCKPILED, { RESOURCE_WHEAT, 2 } },
    { GAME_COMMAND_SET_INDUSTRY_MOTHBALLED, { -1, 1 } },
    { GAME_COMMAND_SET_INDUSTRY_MOTHBALLED, { RESOURCE_TIMBER, -1 } },
    { GAME_COMMAND_SET_IMPORTING, { RESOURCE_MAX, 0 } },
    { GAME_COMMAND_SET_EXPORTING, { RESOURCE_TIMBER, 2 } },
    { GAME_COMMAND_SET_IMPORT_OVER, { RESOURCE_TIMBER, -1 } },
    { GAME_COMMAND_SET_IMPORT_OVER, { -1, 5 } },
    { GAME_COMMAND_SET_EXPORT_OVER, { RESOURCE_TIMBER, 101 } },
    { GAME_COMMAND_SET_TRADE_POLICY, { -1, TRADE_POLICY_1 } },
    { GAME_COMMAND_SET_TRADE_POLICY, { 2, TRADE_POLICY_1 } },
    { GAME_COMMAND_SET_TRADE_POLICY, { LAND_TRADE_POLICY, NO_POLICY } },
    { GAME_COMMAND_SET_TRADE_POLICY, { SEA_TRADE_POLICY, 4 } },
    { GAME_COMMAND_OPEN_TRADE_ROUTE, { -1 } },
    { GAME_COMMAND_OPEN_TRADE_ROUTE, { 1000000 } },
    { GAME_COMMAND_DISPATCH_REQUEST, { -1 } },
    { GAME_COMMAND_DISPATCH_REQUEST, { 1000000 } },
    { GAME_COMMAND_SET_EMPIRE_SERVICE, { -1, 1 } },
    { GAME_COMMAND_SET_EMPIRE_SERVICE, { 0, 1 } },
    { GAME_COMMAND_SET_EMPIRE_SERVICE, { 1000000, 1 } },
    { GAME_COMMAND_SET_EMPIRE_SERVICE, { 1, 2 } },
    { GAME_COMMAND_MARK_MESSAGE_READ, { -1 } },
    { GAME_COMMAND_MARK_MESSAGE_READ, { 1000000 } },
    { GAME_COMMAND_DELETE_MESSAGE, { -1 } },
    { GAME_COMMAND_DELETE_MESSAGE, { 1000000 } },
    { GAME_COMMAND_DELETE_MESSAGES, { -1 } },
    { GAME_COMMAND_DELETE_MESSAGES, { 2 } },
    { GAME_COMMAND_SET_CITY_MINT_OUTPUT, { -1, RESOURCE_GOLD } },
    { GAME_COMMAND_SET_CITY_MINT_OUTPUT, { 1000000, RESOURCE_GOLD } },
    { GAME_COMMAND_ADD_MONUMENT_MODULE, { -1, 1 } },
    { GAME_COMMAND_ADD_MONUMENT_MODULE, { 1000000, 1 } },
    { GAME_COMMAND_RECALL_DEPOT_CART, { -1 } },
    { GAME_COMMAND_RECALL_DEPOT_CART, { 1000000 } },
    { GAME_COMMAND_HOLD_GAMES, { 0 } },
    { GAME_COMMAND_HOLD_GAMES, { 4 } },
    { GAME_COMMAND_PLACE_RACE_BET, { 0, 1 } },
    { GAME_COMMAND_PLACE_RACE_BET, { 5, 1 } },
    { GAME_COMMAND_PLACE_RACE_BET, { 1, 0 } },
    { GAME_COMMAND_PLACE_RACE_BET, { 1, 1000000000 } },
    { GAME_COMMAND_UNDO }, // nothing was built to undo
};

#define ARRAY_COUNT(array) ((int) (sizeof(array) / sizeof((array)[0])))

// A clock that advances irregularly, so that simulation code reading it shows up as a difference
static unsigned int next_clock_step(unsigned int *seed)
{
    *seed = *seed * 1103515245u + 12345u;
    return 1 + (*seed >> 16) % 200;
}

static int load(const headless_options *options, const char *file)
{
    random_set_next_game_seed(options->game_seed);
    if (game_file_load_saved_game(file) != FILE_LOAD_SUCCESS) {
        fprintf(stderr, "headless: unable to load %s\n", file);
        return 0;
    }
    if (options->view >= 0) {
        if (options->view > DIR_6_LEFT || options->view % 2) {
            fprintf(stderr, "headless: the view must be 0, 2, 4 or 6\n");
            return 0;
        }
        building_construction_set_shared(1); // as in a co-op city, where each player turns their own view
        while (city_view_orientation() != options->view) {
            game_orientation_rotate_left();
        }
    }
    return 1;
}

static void run_tick(time_millis *now, unsigned int *clock_seed)
{
    *now += next_clock_step(clock_seed);
    time_set_millis(*now);
    game_tick_run();
}

static void take_sample(state_sample *sample)
{
    sample->num_pieces = game_file_io_hash_state(sample->piece, sample->line);
}

static int is_same_state(const state_sample *a, const state_sample *b)
{
    return a->num_pieces == b->num_pieces && !memcmp(a->piece, b->piece, sizeof(uint64_t) * a->num_pieces);
}

static void run_script(int tick, int print)
{
    int step = tick / HEADLESS_COMMAND_INTERVAL;
    if (tick % HEADLESS_COMMAND_INTERVAL == 0 && step < ARRAY_COUNT(SCRIPT)) {
        int applied = game_command_execute(&SCRIPT[step]);
        if (print) {
            printf("COMMAND %d %d %s\n", tick, (int) SCRIPT[step].type, applied ? "applied" : "refused");
        }
    }
}

static int check_invalid_commands(const headless_options *options)
{
    if (!load(options, options->save_file)) {
        return 2;
    }
    static state_sample before, after;
    take_sample(&before);
    for (int i = 0; i < ARRAY_COUNT(INVALID); i++) {
        int applied = game_command_execute(&INVALID[i]);
        take_sample(&after);
        if (applied || !is_same_state(&before, &after)) {
            printf("headless: invalid command %d was not refused cleanly\n", i);
            return 1;
        }
    }
    printf("headless: %d invalid commands refused\n", ARRAY_COUNT(INVALID));
    return 0;
}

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

static const struct {
    const char *name;
    void (*show)(void); // 0 for an advisor
    int advisor;
    building_type building; // for a building info window
} WINDOWS[] = {
    { "city", window_city_show },
    { "labor advisor", 0, ADVISOR_LABOR },
    { "military advisor", 0, ADVISOR_MILITARY },
    { "imperial advisor", 0, ADVISOR_IMPERIAL },
    { "ratings advisor", 0, ADVISOR_RATINGS },
    { "trade advisor", 0, ADVISOR_TRADE },
    { "population advisor", 0, ADVISOR_POPULATION },
    { "housing advisor", 0, ADVISOR_HOUSING },
    { "health advisor", 0, ADVISOR_HEALTH },
    { "education advisor", 0, ADVISOR_EDUCATION },
    { "entertainment advisor", 0, ADVISOR_ENTERTAINMENT },
    { "religion advisor", 0, ADVISOR_RELIGION },
    { "financial advisor", 0, ADVISOR_FINANCIAL },
    { "chief advisor", 0, ADVISOR_CHIEF },
    { "salary", window_set_salary_show },
    { "donation", window_donate_to_city_show },
    { "gift", window_gift_to_emperor_show },
    { "festival", window_hold_festival_show },
    { "games", show_hold_games },
    { "race bet", window_race_bet_show },
    { "labor priority", show_labor_priority },
    { "message list", window_message_list_show },
    { "overlay menu", window_overlay_menu_show },
    { "empire map", window_empire_show },
    { "resource settings", show_resource_settings },
    { "trade ledger", window_trade_ledger_show },
    { "house info", 0, 0, BUILDING_HOUSE_SMALL_INSULA },
    { "warehouse info", 0, 0, BUILDING_WAREHOUSE },
    { "granary info", 0, 0, BUILDING_GRANARY },
    { "market info", 0, 0, BUILDING_MARKET },
    { "dock info", 0, 0, BUILDING_DOCK },
    { "fort info", 0, 0, BUILDING_FORT_LEGIONARIES },
    { "farm info", 0, 0, BUILDING_WHEAT_FARM },
    { "workshop info", 0, 0, BUILDING_POTTERY_WORKSHOP },
    { "theater info", 0, 0, BUILDING_THEATER },
    { "temple info", 0, 0, BUILDING_SMALL_TEMPLE_CERES },
    { "senate info", 0, 0, BUILDING_SENATE },
    { "barracks info", 0, 0, BUILDING_BARRACKS },
    { "depot info", 0, 0, BUILDING_DEPOT },
    { "roadblock info", 0, 0, BUILDING_ROADBLOCK },
};

#define SWEEP_FRAMES 40
#define SWEEP_FRAME_MILLIS 100

// Keeps commands from being applied, so only what a window changes by itself is seen
static void discard_command(const game_command *command)
{}

// Draws enough frames, with the clock moving, for animations to advance
static void draw_frames(time_millis *now)
{
    for (int i = 0; i < SWEEP_FRAMES; i++) {
        *now += SWEEP_FRAME_MILLIS;
        time_set_millis(*now);
        window_draw(1);
        platform_renderer_render(); // unshown drawing piles up in the renderer
    }
}

static building *first_building_of_group(building_type type)
{
    for (building *b = building_first_of_type(type); b; b = b->next_of_type) {
        if (b->state == BUILDING_STATE_IN_USE) {
            return b;
        }
    }
    return 0;
}

static int run_sweep(const headless_options *options)
{
    static state_sample before, after;
    int changing = 0, unavailable = 0;
    game_command_set_handler(discard_command);
    for (int w = 0; w < ARRAY_COUNT(WINDOWS); w++) {
        if (!load(options, options->save_file)) {
            return 2;
        }
        window_city_show();
        take_sample(&before);
        time_millis now = 0;
        if (WINDOWS[w].show) {
            WINDOWS[w].show();
        } else if (WINDOWS[w].advisor) {
            if (!window_advisors_show_advisor(WINDOWS[w].advisor)) {
                unavailable++;
            }
        } else {
            building *b = first_building_of_group(WINDOWS[w].building);
            if (!b) {
                unavailable++;
                continue;
            }
            window_building_info_show(b->grid_offset);
        }
        draw_frames(&now);
        take_sample(&after);
        if (!is_same_state(&before, &after)) {
            printf("WINDOW %s changes pieces created at file_io.c lines:", WINDOWS[w].name);
            for (int i = 0; i < before.num_pieces; i++) {
                if (before.piece[i] != after.piece[i]) {
                    printf(" %d", before.line[i]);
                }
            }
            printf("\n");
            changing++;
        }
    }
    game_command_set_handler(0);
    printf("headless: %d of %d windows change the state, %d not available in this save\n",
        changing, ARRAY_COUNT(WINDOWS), unavailable);
    fflush(stdout);
    return changing ? 1 : 0;
}

static int run_once(const headless_options *options, unsigned int clock_seed,
    state_sample *samples, int num_samples, int print_commands)
{
    if (!load(options, options->save_file)) {
        return 0;
    }
    time_millis now = 0;
    if (options->fixtures == 1 && !game_headless_fixtures_apply(print_commands)) {
        return 0;
    }
    if (options->fixtures == 2 && !game_headless_scenario_apply(1)) {
        return 0;
    }
    if (options->snapshot_file) {
        // play for a while, then save and load again, as a host does when someone joins
        for (int tick = 0; tick < options->snapshot_at; tick++) {
            run_tick(&now, &clock_seed);
        }
        if (!game_file_write_saved_game(options->snapshot_file) || !load(options, options->snapshot_file)) {
            return 0;
        }
    }
    int sample = 0;
    for (int tick = 0; tick <= options->ticks; tick++) {
        if (tick % options->hash_interval == 0 && sample < num_samples) {
            take_sample(&samples[sample]);
            sample++;
        }
        if (options->fixtures == 2 && tick % 1000 == 0) {
            game_headless_scenario_census();
        }
        if (tick < options->ticks) {
            if (options->commands) {
                run_script(tick, print_commands);
            }
            if (options->fixtures == 2) {
                game_headless_scenario_tick();
            }
            run_tick(&now, &clock_seed);
        }
    }
    return 1;
}

// Points the camera at the building with the most other buildings around it.
// Returns how many buildings that area has.
static int show_busiest_area(void)
{
    const int radius = 8;
    int best_offset = 0;
    int best_neighbors = 0;
    for (int i = 1; i < building_count(); i++) {
        const building *b = building_get(i);
        if (b->state != BUILDING_STATE_IN_USE) {
            continue;
        }
        int neighbors = 0;
        for (int j = 1; j < building_count(); j++) {
            const building *other = building_get(j);
            if (other->state == BUILDING_STATE_IN_USE &&
                abs(other->x - b->x) <= radius && abs(other->y - b->y) <= radius) {
                neighbors++;
            }
        }
        if (neighbors > best_neighbors) {
            best_neighbors = neighbors;
            best_offset = b->grid_offset;
        }
    }
    if (best_offset) {
        city_view_go_to_grid_offset(best_offset);
    }
    return best_neighbors;
}

// Draws the city every capture_interval ticks and appends the raw pixels to the capture file
static int run_capture(const headless_options *options)
{
    if (!load(options, options->save_file)) {
        return 2;
    }
    FILE *fp = fopen(options->capture_file, "wb");
    int width = screen_width();
    int height = screen_height();
    color_t *pixels = malloc(sizeof(color_t) * width * height);
    if (!fp || !pixels) {
        fprintf(stderr, "headless: unable to capture to %s\n", options->capture_file);
        free(pixels);
        if (fp) {
            fclose(fp);
        }
        return 2;
    }
    window_city_show();
    printf("BUSIEST %d\n", show_busiest_area());
    time_millis now = 0;
    unsigned int clock_seed = options->clock_seed;
    int frames = 0;
    int result = 0;
    for (int tick = 0; tick <= options->ticks && !result; tick++) {
        if (tick % options->capture_interval == 0) {
            game_animation_update();
            window_draw(1);
            if (!graphics_renderer()->save_screen_buffer(pixels, 0, 0, width, height, width) ||
                fwrite(pixels, sizeof(color_t), (size_t) width * height, fp) != (size_t) width * height) {
                fprintf(stderr, "headless: unable to write a frame\n");
                result = 2;
            }
            frames++;
        }
        if (tick < options->ticks) {
            run_tick(&now, &clock_seed);
        }
    }
    printf("CAPTURE %d %d %d\n", width, height, frames);
    free(pixels);
    if (fclose(fp)) {
        result = 2;
    }
    fflush(stdout);
    return result;
}

static uint64_t combined_hash(const state_sample *sample)
{
    uint64_t hash = 0;
    for (int i = 0; i < sample->num_pieces; i++) {
        hash = (hash ^ sample->piece[i]) * UINT64_C(1099511628211);
    }
    return hash;
}

static int compare_samples(const state_sample *a, const state_sample *b, int num_samples, int interval)
{
    for (int s = 0; s < num_samples; s++) {
        if (is_same_state(&a[s], &b[s])) {
            continue;
        }
        printf("DIFF at tick %d, pieces created at file_io.c lines:", s * interval);
        for (int i = 0; i < a[s].num_pieces; i++) {
            if (a[s].piece[i] != b[s].piece[i]) {
                printf(" %d", a[s].line[i]);
            }
        }
        printf("\n");
        return 1;
    }
    return 0;
}

int game_headless_run(const headless_options *options)
{
    if (options->ticks < 0 || options->hash_interval <= 0) {
        fprintf(stderr, "headless: invalid tick count or interval\n");
        return 2;
    }
    if (setting_monthly_autosave()) {
        setting_toggle_monthly_autosave();
    }
    config_set(CONFIG_GP_CH_YEARLY_AUTOSAVE, 0);
    if (options->capture_file) {
        if (options->capture_interval <= 0) {
            fprintf(stderr, "headless: invalid capture interval\n");
            return 2;
        }
        return run_capture(options);
    }

    if (options->fuzz_events > 0) {
        headless_fuzz_options fuzz = { options->save_file, options->fuzz_events, options->fuzz_seed,
            options->game_seed, options->fuzz_window, options->fuzz_trace };
        return game_headless_fuzz(&fuzz);
    }
    if (options->round_trip_file) {
        return load(options, options->save_file) ? game_headless_round_trip(options->round_trip_file) : 2;
    }
    if (options->previews) {
        return game_headless_preview_run(options);
    }
    if (options->sweep) {
        int windows = run_sweep(options);
        int views = game_headless_view_state_run(options);
        return windows > views ? windows : views;
    }
    if (options->commands) {
        int invalid_result = check_invalid_commands(options);
        if (invalid_result) {
            fflush(stdout);
            return invalid_result;
        }
    }

    int num_samples = options->ticks / options->hash_interval + 1;
    state_sample *first = calloc(num_samples, sizeof(state_sample));
    state_sample *second = calloc(num_samples, sizeof(state_sample));
    int result = 2;
    if (first && second &&
        run_once(options, options->clock_seed, first, num_samples, 1) &&
        run_once(options, options->clock_seed + 1, second, num_samples, 0)) {
        for (int s = 0; s < num_samples; s++) {
            for (int i = 0; options->print_pieces && i < first[s].num_pieces; i++) {
                printf("PIECE %d %d %016" PRIx64 "\n", s * options->hash_interval, first[s].line[i], first[s].piece[i]);
            }
            printf("HASH %d %016" PRIx64 "\n", s * options->hash_interval, combined_hash(&first[s]));
        }
        result = compare_samples(first, second, num_samples, options->hash_interval);
        printf(result ? "headless: runs differ\n" : "headless: runs match\n");
    }
    free(first);
    free(second);
    fflush(stdout);
    return result;
}
