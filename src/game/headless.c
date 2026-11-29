#include "headless.h"

#include "building/building.h"
#include "city/view.h"
#include "core/config.h"
#include "core/random.h"
#include "core/time.h"
#include "game/animation.h"
#include "game/file.h"
#include "game/file_io.h"
#include "game/settings.h"
#include "game/tick.h"
#include "graphics/renderer.h"
#include "graphics/screen.h"
#include "graphics/window.h"
#include "window/city.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int num_pieces;
    uint64_t piece[SAVEGAME_MAX_HASHED_PIECES];
    int line[SAVEGAME_MAX_HASHED_PIECES];
} state_sample;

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
    return 1;
}

static void run_tick(time_millis *now, unsigned int *clock_seed)
{
    *now += next_clock_step(clock_seed);
    time_set_millis(*now);
    game_tick_run();
}

static int run_once(const headless_options *options, unsigned int clock_seed,
    state_sample *samples, int num_samples)
{
    if (!load(options, options->save_file)) {
        return 0;
    }
    time_millis now = 0;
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
            samples[sample].num_pieces = game_file_io_hash_state(samples[sample].piece, samples[sample].line);
            sample++;
        }
        if (tick < options->ticks) {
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
        if (a[s].num_pieces == b[s].num_pieces &&
            !memcmp(a[s].piece, b[s].piece, sizeof(uint64_t) * a[s].num_pieces)) {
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

    int num_samples = options->ticks / options->hash_interval + 1;
    state_sample *first = calloc(num_samples, sizeof(state_sample));
    state_sample *second = calloc(num_samples, sizeof(state_sample));
    int result = 2;
    if (first && second &&
        run_once(options, options->clock_seed, first, num_samples) &&
        run_once(options, options->clock_seed + 1, second, num_samples)) {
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
