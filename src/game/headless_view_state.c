#include "headless_view_state.h"

#include "building/building.h"
#include "building/destruction.h"
#include "city/view.h"
#include "core/random.h"
#include "core/time.h"
#include "game/animation.h"
#include "game/file.h"
#include "game/file_io.h"
#include "game/time.h"
#include "graphics/window.h"
#include "map/building.h"
#include "map/data.h"
#include "map/grid.h"
#include "map/property.h"
#include "map/sprite.h"
#include "map/terrain.h"
#include "platform/renderer.h"
#include "scenario/data.h"
#include "scenario/earthquake.h"
#include "window/city.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define FRAMES_PER_SPOT 12
#define FRAME_MILLIS 100
#define SPOT_SPACING 12
#define EARTHQUAKE_MAX_STEPS 100000

typedef struct {
    int num_pieces;
    uint64_t piece[SAVEGAME_MAX_HASHED_PIECES];
    int line[SAVEGAME_MAX_HASHED_PIECES];
} city_hash;

static time_millis now;

static int load(const headless_options *options)
{
    random_set_next_game_seed(options->game_seed);
    if (game_file_load_saved_game(options->save_file) != FILE_LOAD_SUCCESS) {
        fprintf(stderr, "headless: unable to load %s\n", options->save_file);
        return 0;
    }
    window_city_show();
    return 1;
}

static void draw_at(int grid_offset)
{
    city_view_go_to_grid_offset(grid_offset);
    for (int i = 0; i < FRAMES_PER_SPOT; i++) {
        now += FRAME_MILLIS;
        time_set_millis(now);
        game_animation_update();
        window_draw(1);
        platform_renderer_render(); // unshown drawing piles up in the renderer
    }
}

static void take_hash(city_hash *hash)
{
    hash->num_pieces = game_file_io_hash_state(hash->piece, hash->line);
}

static int report_difference(const char *check, const city_hash *a, const city_hash *b)
{
    if (a->num_pieces == b->num_pieces && !memcmp(a->piece, b->piece, sizeof(uint64_t) * a->num_pieces)) {
        return 0;
    }
    printf("VIEW %s: FAIL, pieces created at file_io.c lines differ:", check);
    for (int i = 0; i < a->num_pieces; i++) {
        if (a->piece[i] != b->piece[i]) {
            printf(" %d", a->line[i]);
        }
    }
    printf("\n");
    return 1;
}

static int check_whole_map(const headless_options *options)
{
    if (!load(options)) {
        return 2;
    }
    static city_hash before, after;
    take_hash(&before);
    for (int y = SPOT_SPACING / 2; y < map_data.height; y += SPOT_SPACING) {
        for (int x = SPOT_SPACING / 2; x < map_data.width; x += SPOT_SPACING) {
            draw_at(map_grid_offset(x, y));
        }
    }
    take_hash(&after);
    if (report_difference("whole map drawn", &before, &after)) {
        return 1;
    }
    printf("VIEW whole map drawn: ok\n");
    return 0;
}

static int check_left_over_sprite(const headless_options *options)
{
    if (!load(options)) {
        return 2;
    }
    int grid_offset = 0;
    for (int y = map_data.height / 4; y < map_data.height && !grid_offset; y++) {
        for (int x = map_data.width / 4; x < map_data.width && !grid_offset; x++) {
            int offset = map_grid_offset(x, y);
            if (!map_terrain_is(offset, TERRAIN_NOT_CLEAR) && !map_building_at(offset)) {
                grid_offset = offset;
            }
        }
    }
    if (!grid_offset) {
        printf("VIEW left over sprite: skipped, no empty land\n");
        return 0;
    }
    // what older versions could leave behind, and a saved game may still hold
    map_sprite_animation_set(grid_offset, 3);
    static city_hash before, after;
    take_hash(&before);
    draw_at(grid_offset);
    take_hash(&after);
    if (report_difference("left over sprite", &before, &after)) {
        return 1;
    }
    printf("VIEW left over sprite: ok\n");
    return 0;
}

// Burns down a building of one tile, maybe watches it, then lets an earthquake open under the ruin.
// Returns the ruin's tile, or 0 if this could not be set up.
static int quake_under_ruin(const headless_options *options, int watch, city_hash *hash, int *sprite_before)
{
    if (!load(options)) {
        return 0;
    }
    building *victim = 0;
    for (int i = 1; i < building_count() && !victim; i++) {
        building *b = building_get(i);
        if (b->state == BUILDING_STATE_IN_USE && (b->house_size == 1 || b->type == BUILDING_PREFECTURE ||
            b->type == BUILDING_ENGINEERS_POST)) {
            victim = b;
        }
    }
    if (!victim) {
        printf("VIEW earthquake under a ruin: skipped, nothing small to burn down\n");
        return 0;
    }
    int grid_offset = victim->grid_offset;
    building_destroy_by_fire(victim);
    if (building_get(map_building_at(grid_offset))->type != BUILDING_BURNING_RUIN) {
        printf("VIEW earthquake under a ruin: skipped, the building did not leave a burning ruin\n");
        return 0;
    }
    if (watch) {
        draw_at(grid_offset);
    }
    *sprite_before = map_sprite_animation_at(grid_offset);

    for (int y = 0; y < map_data.height; y++) {
        for (int x = 0; x < map_data.width; x++) {
            map_property_clear_future_earthquake(map_grid_offset(x, y));
        }
    }
    map_property_mark_future_earthquake(grid_offset);
    scenario.earthquake.severity = EARTHQUAKE_CUSTOM;
    scenario.earthquake.pattern = EARTHQUAKE_PATTERN_RIGHT_LEFT;
    scenario.earthquake.year = 1;
    random_set_next_game_seed(options->game_seed);
    scenario_earthquake_init();
    game_time_init(scenario.start_year + scenario.earthquake.year);
    for (int i = 0; i < EARTHQUAKE_MAX_STEPS && map_property_is_future_earthquake(grid_offset); i++) {
        scenario_earthquake_process();
        if (!scenario_earthquake_is_in_progress()) {
            game_time_advance_month();
        }
    }
    if (map_property_is_future_earthquake(grid_offset) || map_building_at(grid_offset)) {
        printf("VIEW earthquake under a ruin: skipped, the earthquake did not reach it\n");
        return 0;
    }
    take_hash(hash);
    return grid_offset;
}

static int check_ruin_under_earthquake(const headless_options *options)
{
    static city_hash unwatched, watched;
    int sprite_unwatched = 0, sprite_watched = 0;
    if (!quake_under_ruin(options, 0, &unwatched, &sprite_unwatched) ||
        !quake_under_ruin(options, 1, &watched, &sprite_watched)) {
        return 0; // why was printed
    }
    if (sprite_watched == sprite_unwatched) {
        printf("VIEW earthquake under a ruin: FAIL, watching the ruin did not animate it\n");
        return 1;
    }
    if (report_difference("earthquake under a ruin", &unwatched, &watched)) {
        return 1;
    }
    printf("VIEW earthquake under a ruin: ok\n");
    return 0;
}

int game_headless_view_state_run(const headless_options *options)
{
    int (*const checks[])(const headless_options *) = {
        check_whole_map, check_left_over_sprite, check_ruin_under_earthquake
    };
    int result = 0;
    for (int i = 0; i < (int) (sizeof(checks) / sizeof(checks[0])); i++) {
        int check = checks[i](options);
        if (check > result) {
            result = check;
        }
    }
    fflush(stdout);
    return result;
}
