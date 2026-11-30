#include "headless_preview.h"

#include "building/building.h"
#include "building/construction.h"
#include "building/count.h"
#include "building/destruction.h"
#include "building/menu.h"
#include "building/monument.h"
#include "building/properties.h"
#include "building/rotation.h"
#include "building/type.h"
#include "city/buildings.h"
#include "city/message.h"
#include "city/view.h"
#include "core/array.h"
#include "core/config.h"
#include "core/direction.h"
#include "core/random.h"
#include "core/time.h"
#include "figure/action.h"
#include "figure/figure.h"
#include "figure/roamer_preview.h"
#include "figuretype/animal.h"
#include "game/command.h"
#include "game/file.h"
#include "game/file_io.h"
#include "game/settings.h"
#include "game/tick.h"
#include "graphics/screen.h"
#include "graphics/window.h"
#include "input/hotkey.h"
#include "input/mouse.h"
#include "map/building.h"
#include "map/bridge.h"
#include "map/building_tiles.h"
#include "map/grid.h"
#include "map/property.h"
#include "map/routing.h"
#include "map/routing_data.h"
#include "map/sprite.h"
#include "map/terrain.h"
#include "map/tiles.h"
#include "window/city.h"
#include "window/message_list.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define WARMUP_TICKS 100
#define HOVER_TICKS 5
#define DRAG_TICKS 60
#define AFTER_TICKS 40
#define TICKS (HOVER_TICKS + DRAG_TICKS + AFTER_TICKS)
#define RELEASE_TICK (HOVER_TICKS + DRAG_TICKS)
#define MOVE_INTERVAL 7
#define PARTNER_INTERVAL 9
#define DRAGS_PER_TOOL 3
#define MAX_CANDIDATES 80
#define COLLAPSED_BUILDINGS 12
#define BUILD_CANDIDATES 40
#define RANDOM_COMMANDS 3000
#define RANDOM_COMMANDS_PER_CITY 300
#define ANIMAL_SITES 5000
#define ANIMAL_TRIES 30
#define TICKS_BETWEEN_TRIES 20
#define HIPPODROME_CLEARINGS 40
#define INTERFACE_CANDIDATES 30
#define ROUTE_COUNTERS_SIZE 16
#define MESSAGE_FRAMES 1000
#define PLAYS_PER_TOOL 6
#define PLAY_REACH 220
#define MAX_PLAY_COMMANDS 16
#define TICKS_BETWEEN_PLAYS 5
#define COUNT_OF(array) ((int) (sizeof(array) / sizeof(array[0])))

typedef enum {
    NEAR_BUILDINGS,
    ON_WATER,
    ON_OPEN_LAND,
    ON_BRIDGE,
    ON_RUBBLE,
    ON_ROAD
} drag_area;

typedef struct {
    const char *name;
    building_type type;
    int length; // longest drag in tiles, 0 for buildings placed with a click
    drag_area area;
} tool;

static const tool TOOLS[] = {
    { "road", BUILDING_ROAD, 8, NEAR_BUILDINGS },
    { "highway", BUILDING_HIGHWAY, 6, NEAR_BUILDINGS },
    { "wall", BUILDING_WALL, 8, NEAR_BUILDINGS },
    { "aqueduct", BUILDING_AQUEDUCT, 8, NEAR_BUILDINGS },
    { "reservoir", BUILDING_DRAGGABLE_RESERVOIR, 10, NEAR_BUILDINGS },
    { "house", BUILDING_HOUSE_VACANT_LOT, 4, NEAR_BUILDINGS },
    { "clear", BUILDING_CLEAR_LAND, 4, NEAR_BUILDINGS },
    { "clear bridge", BUILDING_CLEAR_LAND, 2, ON_BRIDGE },
    { "repair", BUILDING_REPAIR_LAND, 3, ON_RUBBLE },
    { "plaza", BUILDING_PLAZA, 5, NEAR_BUILDINGS },
    { "gardens", BUILDING_GARDENS, 4, NEAR_BUILDINGS },
    { "overgrown gardens", BUILDING_OVERGROWN_GARDENS, 4, NEAR_BUILDINGS },
    { "elm trees", BUILDING_ELM_TREE, 4, NEAR_BUILDINGS },
    { "garden path", BUILDING_GARDEN_PATH, 5, NEAR_BUILDINGS },
    { "hedge", BUILDING_HEDGE_DARK, 5, NEAR_BUILDINGS },
    { "colonnade", BUILDING_COLONNADE, 5, NEAR_BUILDINGS },
    { "garden wall", BUILDING_LOOPED_GARDEN_WALL, 5, NEAR_BUILDINGS },
    { "column", BUILDING_DECORATIVE_COLUMN, 4, NEAR_BUILDINGS },
    { "palisade", BUILDING_PALISADE, 6, NEAR_BUILDINGS },
    { "low bridge", BUILDING_LOW_BRIDGE, 0, ON_WATER },
    { "ship bridge", BUILDING_SHIP_BRIDGE, 0, ON_WATER },
    { "fort", BUILDING_FORT_LEGIONARIES, 0, ON_OPEN_LAND },
    { "statue", BUILDING_SMALL_STATUE, 0, NEAR_BUILDINGS },
    { "warehouse", BUILDING_WAREHOUSE, 0, NEAR_BUILDINGS },
    { "prefecture", BUILDING_PREFECTURE, 0, NEAR_BUILDINGS },
    { "gatehouse", BUILDING_GATEHOUSE, 0, NEAR_BUILDINGS },
    { "tower", BUILDING_TOWER, 0, NEAR_BUILDINGS },
    { "reservoir building", BUILDING_RESERVOIR, 0, NEAR_BUILDINGS },
    { "hippodrome", BUILDING_HIPPODROME, 0, ON_OPEN_LAND },
    { "temple", BUILDING_SMALL_TEMPLE_CERES, 0, NEAR_BUILDINGS },
    { "roadblock", BUILDING_ROADBLOCK, 0, ON_ROAD },
};

// What the other player builds while the drag is held, in turn
static const int PARTNER_TOOLS[] = { 0, 2, 23, 10, 9, 3, 4, 5, 6, 1, 12, 14 };

static const game_command COMMANDS[] = {
    { GAME_COMMAND_SET_TAX_RATE, { 9 } },
    { GAME_COMMAND_SET_WAGES, { 38 } },
    { GAME_COMMAND_SET_LABOR_PRIORITY, { 1, 1 } },
    { GAME_COMMAND_HOLD_FESTIVAL, { 2, 1 } },
    { GAME_COMMAND_REFRESH_CITY_FIGURES },
    { GAME_COMMAND_SET_STOCKPILED, { 1, 1 } },
};

typedef struct {
    int x0, y0, x1, y1;
} drag;

typedef enum {
    NOBODY_PREVIEWS,
    PREVIEW_LIFTED,
    PREVIEW_LEFT_ON_MAP
} preview_mode;

typedef struct {
    int num_pieces;
    uint64_t piece[SAVEGAME_MAX_HASHED_PIECES];
    int line[SAVEGAME_MAX_HASHED_PIECES];
    uint64_t routes;
} sample;

typedef struct {
    drag own;
    int num_partner;
    int partner_tool[DRAG_TICKS / PARTNER_INTERVAL + 1];
    drag partner[DRAG_TICKS / PARTNER_INTERVAL + 1];
} test_case;

static const headless_options *options;
static unsigned int seed;
static time_millis now;
static unsigned int clock_seed;

static int pick(int limit)
{
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) % limit;
}

static int is_bridge_type(building_type type)
{
    return type == BUILDING_LOW_BRIDGE || type == BUILDING_SHIP_BRIDGE;
}

// What drawing the cursor over water does, and what applying a command that builds a bridge has to do
static void aim_bridge(building_type type, const drag *d)
{
    if (is_bridge_type(type)) {
        static grid_slice blocked;
        int length, direction;
        map_bridge_calculate_length_direction(d->x0, d->y0, &length, &direction, &blocked);
    }
}

static void run_tick(void)
{
    clock_seed = clock_seed * 1103515245u + 12345u;
    now += 1 + (clock_seed >> 16) % 200;
    time_set_millis(now);
    game_tick_run();
}

static void hash_bytes(uint64_t *hash, const void *data, size_t size)
{
    const uint8_t *bytes = data;
    for (size_t i = 0; i < size; i++) {
        *hash = (*hash ^ bytes[i]) * 1099511628211ULL;
    }
}

static void take_sample(sample *s)
{
    s->num_pieces = game_file_io_hash_state(s->piece, s->line);
    s->routes = 14695981039346656037ULL;
    hash_bytes(&s->routes, &terrain_land_citizen, sizeof(terrain_land_citizen));
    hash_bytes(&s->routes, &terrain_land_noncitizen, sizeof(terrain_land_noncitizen));
    hash_bytes(&s->routes, &terrain_water, sizeof(terrain_water));
    hash_bytes(&s->routes, &terrain_walls, sizeof(terrain_walls));
}

static int is_same_sample(const sample *a, const sample *b)
{
    return a->num_pieces == b->num_pieces && a->routes == b->routes &&
        !memcmp(a->piece, b->piece, sizeof(uint64_t) * a->num_pieces);
}

static void start_drag(building_type type, const drag *d)
{
    building_construction_set_type(type, 0);
    aim_bridge(type, d);
    building_construction_start(d->x0, d->y0, map_grid_offset(d->x0, d->y0));
    if (building_construction_in_progress()) {
        building_construction_update(d->x1, d->y1, map_grid_offset(d->x1, d->y1));
    }
}

// Builds in one go, as applying a build command would
static void build(building_type type, const drag *d)
{
    // a command has to bring its own rotation, whatever this player last turned theirs to
    building_rotation_reset_rotation();
    start_drag(type, d);
    if (building_construction_in_progress()) {
        building_construction_place();
    }
    building_construction_cancel();
    building_construction_clear_type();
    window_city_show(); // closes any question the placement asked
}

// Loads the save, plays for a while and damages some buildings so that there is something to repair
static int load_city(void)
{
    building_construction_cancel();
    building_construction_clear_type();
    random_set_next_game_seed(options->game_seed);
    if (game_file_load_saved_game(options->save_file) != FILE_LOAD_SUCCESS) {
        fprintf(stderr, "headless: unable to load %s\n", options->save_file);
        return 0;
    }
    window_city_show();
    now = 0;
    clock_seed = options->clock_seed;
    for (int i = 0; i < WARMUP_TICKS; i++) {
        run_tick();
    }
    int collapsed = 0;
    for (int i = 1; i < building_count() && collapsed < COLLAPSED_BUILDINGS; i += 17) {
        building *b = building_get(i);
        if (b->state == BUILDING_STATE_IN_USE && !b->prev_part_building_id &&
            !building_properties_for_type(b->type)->shared) {
            building_destroy_by_collapse(b);
            collapsed++;
        }
    }
    // and builds a bridge, if there is a place for one, so that there is one to demolish
    int width, height;
    map_grid_size(&width, &height);
    int bridged = 0;
    for (int y = 2; y < height - 2 && !bridged; y++) {
        for (int x = 2; x < width - 2 && !bridged; x++) {
            int grid_offset = map_grid_offset(x, y);
            if (map_terrain_is(grid_offset, TERRAIN_WATER)) {
                drag d = { x, y, x, y };
                build(BUILDING_LOW_BRIDGE, &d);
                bridged = map_terrain_is(grid_offset, TERRAIN_ROAD);
            }
        }
    }
    return 1;
}

static uint64_t hash_map(void)
{
    uint64_t hash = 14695981039346656037ULL;
    for (int i = 0; i < GRID_SIZE * GRID_SIZE; i++) {
        int terrain = map_terrain_get(i);
        int plaza = map_property_is_plaza_earthquake_or_overgrown_garden(i);
        hash_bytes(&hash, &plaza, sizeof(plaza));
        unsigned int building_id = map_building_at(i);
        hash_bytes(&hash, &terrain, sizeof(terrain));
        hash_bytes(&hash, &building_id, sizeof(building_id));
    }
    return hash;
}

static int pick_anchor(drag_area area, int *x, int *y)
{
    static int offsets[GRID_SIZE * GRID_SIZE];
    int count = 0;
    int width, height;
    map_grid_size(&width, &height);
    for (int ty = 2; ty < height - 6; ty++) {
        for (int tx = 2; tx < width - 6; tx++) {
            int grid_offset = map_grid_offset(tx, ty);
            int match = 0;
            switch (area) {
                case NEAR_BUILDINGS:
                    match = map_building_at(grid_offset) != 0;
                    break;
                case ON_WATER:
                    match = map_terrain_is(grid_offset, TERRAIN_WATER) &&
                        map_terrain_count_directly_adjacent_with_type(grid_offset, TERRAIN_WATER) == 3;
                    break;
                case ON_OPEN_LAND:
                    match = !map_terrain_is(grid_offset, TERRAIN_NOT_CLEAR);
                    break;
                case ON_BRIDGE:
                    match = map_terrain_is(grid_offset, TERRAIN_WATER) && map_terrain_is(grid_offset, TERRAIN_ROAD);
                    break;
                case ON_RUBBLE:
                    match = map_terrain_is(grid_offset, TERRAIN_RUBBLE);
                    break;
                case ON_ROAD:
                    match = map_terrain_is(grid_offset, TERRAIN_ROAD) &&
                        !map_terrain_is(grid_offset, TERRAIN_WATER) && !map_building_at(grid_offset);
                    break;
            }
            if (match) {
                offsets[count++] = grid_offset;
            }
        }
    }
    if (!count) {
        return 0;
    }
    int grid_offset = offsets[pick(count)];
    *x = map_grid_offset_to_x(grid_offset);
    *y = map_grid_offset_to_y(grid_offset);
    return 1;
}

static int clamp(int value, int max)
{
    return value < 2 ? 2 : (value > max ? max : value);
}

static void random_drag(const tool *t, int x, int y, drag *d)
{
    int width, height;
    map_grid_size(&width, &height);
    int jitter = t->area == NEAR_BUILDINGS ? 6 : 0;
    d->x0 = clamp(x + (jitter ? pick(2 * jitter + 1) - jitter : 0), width - 6);
    d->y0 = clamp(y + (jitter ? pick(2 * jitter + 1) - jitter : 0), height - 6);
    d->x1 = t->length ? clamp(d->x0 + pick(2 * t->length + 1) - t->length, width - 6) : d->x0;
    d->y1 = t->length ? clamp(d->y0 + pick(2 * t->length + 1) - t->length, height - 6) : d->y0;
}

/**
 * Looks for a drag that builds something, near the given tile if there is one. The city is
 * changed in the process, so it has to be loaded again afterwards.
 */
static int find_drag(const tool *t, int near_x, int near_y, drag *d)
{
    for (int i = 0; i < MAX_CANDIDATES; i++) {
        int x = near_x, y = near_y;
        if ((near_x < 0 || t->area != NEAR_BUILDINGS) && !pick_anchor(t->area, &x, &y) &&
            (t->area != NEAR_BUILDINGS || !pick_anchor(ON_OPEN_LAND, &x, &y))) {
            return 0;
        }
        random_drag(t, x, y, d);
        uint64_t before = hash_map();
        if (t->area == ON_BRIDGE || t->area == ON_RUBBLE) {
            // clearing a bridge and repairing ask first, so the preview is all that happens here
            return 1;
        }
        build(t->type, d);
        if (hash_map() != before) {
            return 1;
        }
    }
    return 0;
}

static void hover(building_type type, const drag *d)
{
    building_construction_set_type(type, 0);
    aim_bridge(type, d);
    if (type == BUILDING_CLEAR_LAND || type == BUILDING_REPAIR_LAND) {
        // what drawing the cursor over the map does
        int grid_offset = map_grid_offset(d->x0, d->y0);
        map_property_clear_constructing_and_deleted();
        map_building_tiles_mark_deleting(grid_offset);
        map_tiles_clear_highway(grid_offset, 1);
    }
}

// Plays one scenario. Fills samples, or compares against them. Returns the first different tick or -1.
static int play_ticks(const tool *t, const test_case *s, preview_mode mode, sample *samples, int *line)
{
    static sample current;
    for (int tick = 0; tick < TICKS; tick++) {
        if (mode != PREVIEW_LEFT_ON_MAP) {
            building_construction_lift_preview();
        }
        if (tick >= HOVER_TICKS && tick < RELEASE_TICK) {
            int since_start = tick - HOVER_TICKS;
            if (since_start % PARTNER_INTERVAL == PARTNER_INTERVAL / 2) {
                int p = since_start / PARTNER_INTERVAL;
                if (p < s->num_partner) {
                    if (mode == PREVIEW_LEFT_ON_MAP) {
                        // the other player's command reaches a map with the preview still on it
                        building_construction_lift_preview();
                    }
                    build(TOOLS[s->partner_tool[p]].type, &s->partner[p]);
                }
                game_command_execute(&COMMANDS[p % COUNT_OF(COMMANDS)]);
                if (mode == PREVIEW_LEFT_ON_MAP) {
                    building_construction_redraw_preview();
                }
            }
        }
        if (tick == RELEASE_TICK) {
            // the dragging player's own building arrives like any other command
            if (mode == PREVIEW_LEFT_ON_MAP) {
                building_construction_cancel();
            }
            build(t->type, &s->own);
        }
        run_tick();
        take_sample(&current);
        if (mode == NOBODY_PREVIEWS) {
            samples[tick] = current;
        } else if (!is_same_sample(&current, &samples[tick])) {
            *line = 0;
            for (int i = 0; i < current.num_pieces; i++) {
                if (current.piece[i] != samples[tick].piece[i]) {
                    printf("  tick %d differs in the piece created at file_io.c line %d\n", tick, current.line[i]);
                    *line = current.line[i];
                }
            }
            if (current.routes != samples[tick].routes) {
                printf("  tick %d differs in the passability grids\n", tick);
            }
            return tick;
        }
        if (mode != PREVIEW_LEFT_ON_MAP) {
            building_construction_redraw_preview();
        }
        if (mode == NOBODY_PREVIEWS) {
            continue;
        }
        if (tick < HOVER_TICKS) {
            hover(t->type, &s->own);
        }
        if (tick == HOVER_TICKS - 1) {
            start_drag(t->type, &s->own);
        } else if (tick >= HOVER_TICKS && tick < RELEASE_TICK) {
            if ((tick - HOVER_TICKS) % MOVE_INTERVAL == 0 && building_construction_in_progress()) {
                // move back and forth between the start and the end of the drag
                int at_end = ((tick - HOVER_TICKS) / MOVE_INTERVAL) % 2;
                int x = at_end ? s->own.x1 : (s->own.x0 + s->own.x1) / 2;
                int y = at_end ? s->own.y1 : (s->own.y0 + s->own.y1) / 2;
                building_construction_update(x, y, map_grid_offset(x, y));
            }
        } else if (tick == RELEASE_TICK) {
            building_construction_cancel();
            building_construction_clear_type();
        }
    }
    return -1;
}

// A message waits for a drag to end, and showing it marks it read in the saved city. Only one side
// of the comparison drags, so no message shows on either.
static int play(const tool *t, const test_case *s, preview_mode mode, sample *samples, int *line)
{
    city_message_defer_popups(1);
    int result = play_ticks(t, s, mode, samples, line);
    city_message_defer_popups(0);
    return result;
}

typedef enum {
    DIRECTLY,
    AS_A_COMMAND
} build_way;

/**
 * Releases a drag, either placing it straight away as a lone player does, or issuing it as a command
 * while this machine's player has since picked up another tool and is dragging that.
 */
static int build_with(build_way way, const tool *t, const drag *d, const building_rotation_settings *rotation,
    building_construction_question confirmed, const tool *other, const drag *other_drag)
{
    building_construction_set_shared(way == AS_A_COMMAND);
    building_construction_set_type(t->type, 0);
    building_rotation_set_settings(rotation);
    if (t->type == BUILDING_HIPPODROME) {
        // what drawing the cursor does
        building_rotation_force_two_orientations();
    }
    aim_bridge(t->type, d);
    building_construction_start(d->x0, d->y0, map_grid_offset(d->x0, d->y0));
    int ok = building_construction_in_progress();
    if (ok) {
        building_construction_update(d->x1, d->y1, map_grid_offset(d->x1, d->y1));
    }
    if (way == DIRECTLY) {
        if (ok) {
            building_construction_clear_set_deferred(1);
            if (building_construction_place()) {
                building_construction_clear_answer(confirmed);
            }
            building_construction_clear_set_deferred(0);
        }
        map_property_clear_constructing_and_deleted();
    } else if (ok) {
        building_construction_order order;
        if (!building_construction_release(&order)) {
            printf("BUILD %s: the drag could not be released\n", t->name);
            return 0;
        }
        order.confirmed = confirmed;
        start_drag(other->type, other_drag);
        building_rotation_settings mine = { 2, 1, 2 };
        building_rotation_set_settings(&mine);
        building_type my_type = building_construction_type();
        int dragging = building_construction_in_progress();
        game_command_issue_build(&order);
        building_rotation_get_settings(&mine);
        if (building_construction_type() != my_type || building_construction_in_progress() != dragging ||
            mine.rotation != 2 || mine.variant != 1 || mine.road_orientation != 2) {
            printf("BUILD %s: the command changed this player's own selection\n", t->name);
            ok = 0;
        } else {
            ok = 1;
        }
        building_construction_cancel();
    }
    building_construction_clear_type();
    building_rotation_reset_rotation();
    window_city_show();
    building_construction_set_shared(0);
    return way == DIRECTLY || ok || !building_construction_in_progress();
}

static int compare(const char *name, const char *when, const sample *expected)
{
    static sample current;
    take_sample(&current);
    if (is_same_sample(&current, expected)) {
        return 1;
    }
    for (int i = 0; i < current.num_pieces; i++) {
        if (current.piece[i] != expected->piece[i]) {
            printf("  %s differs in the piece created at file_io.c line %d\n", when, current.line[i]);
        }
    }
    if (current.routes != expected->routes) {
        printf("  %s differs in the passability grids\n", when);
    }
    printf("BUILD %s: the command and the direct drag differ %s\n", name, when);
    return 0;
}

// Open ground long enough for a hippodrome is too rare to hit by chance
static int pick_hippodrome_site(int skip, int *x, int *y)
{
    int width, height;
    map_grid_size(&width, &height);
    for (int ty = 2; ty < height - 6; ty++) {
        for (int tx = 2; tx < width - 16; tx++) {
            int left = tx, top = ty;
            building_construction_offset_start_from_orientation(&left, &top, 5);
            if (map_tiles_are_clear(left, top, 5, TERRAIN_ALL, 1) &&
                map_tiles_are_clear(left + 5, top, 5, TERRAIN_ALL, 1) &&
                map_tiles_are_clear(left + 10, top, 5, TERRAIN_ALL, 1) && !skip--) {
                *x = tx;
                *y = ty;
                return 1;
            }
        }
    }
    return 0;
}

// Where a hippodrome would fit if the trees, roads and ordinary buildings there were cleared away
static int clear_hippodrome_site(void)
{
    int width, height;
    map_grid_size(&width, &height);
    int removable = TERRAIN_TREE | TERRAIN_SHRUB | TERRAIN_BUILDING | TERRAIN_GARDEN | TERRAIN_ROAD |
        TERRAIN_RUBBLE;
    int attempts = 0;
    for (int ty = 3; ty < height - 9 && attempts < HIPPODROME_CLEARINGS; ty++) {
        for (int tx = 3; tx < width - 19 && attempts < HIPPODROME_CLEARINGS; tx++) {
            int left = tx, top = ty;
            building_construction_offset_start_from_orientation(&left, &top, 5);
            int fits = 1;
            for (int y = top; y < top + 5 && fits; y++) {
                for (int x = left; x < left + 15 && fits; x++) {
                    fits = !map_terrain_is(map_grid_offset(x, y), TERRAIN_NOT_CLEAR & ~removable);
                }
            }
            if (!fits) {
                continue;
            }
            attempts++;
            drag d = { left, top, left + 14, top + 4 };
            build(BUILDING_CLEAR_LAND, &d);
            int x, y;
            if (pick_hippodrome_site(0, &x, &y)) {
                return 1;
            }
            // something there stayed, such as a bridge, a fort or people
            if (!load_city()) {
                return 0;
            }
        }
    }
    return 0;
}

// A fort needs room for itself and, to one side, for its parade ground
static int pick_fort_site(int rotation, int *x, int *y)
{
    static const int GROUND_X[] = { 3, -1, -4, 0 };
    static const int GROUND_Y[] = { -1, -4, 0, 3 };
    static int sites[GRID_SIZE * GRID_SIZE];
    int width, height, count = 0;
    map_grid_size(&width, &height);
    for (int ty = 6; ty < height - 8; ty++) {
        for (int tx = 6; tx < width - 8; tx++) {
            int left = tx, top = ty;
            building_construction_offset_start_from_orientation(&left, &top, 3);
            if (map_tiles_are_clear(left, top, 3, TERRAIN_ALL, 1) &&
                map_tiles_are_clear(left + GROUND_X[rotation], top + GROUND_Y[rotation], 4, TERRAIN_ALL, 0) &&
                !map_tiles_exists_outskirts(left, top, 3) &&
                !map_tiles_exists_outskirts(left + GROUND_X[rotation], top + GROUND_Y[rotation], 4)) {
                sites[count++] = map_grid_offset(tx, ty);
            }
        }
    }
    if (!count) {
        return 0;
    }
    int grid_offset = sites[pick(count)];
    *x = map_grid_offset_to_x(grid_offset);
    *y = map_grid_offset_to_y(grid_offset);
    return 1;
}

// Forts are refused in a city without a mess hall, so such a city gets one first
static void add_mess_hall(void)
{
    int width, height;
    map_grid_size(&width, &height);
    for (int y = 2; y < height - 6 && !city_buildings_has_mess_hall(); y++) {
        for (int x = 2; x < width - 6 && !city_buildings_has_mess_hall(); x++) {
            int left = x, top = y;
            int size = building_properties_for_type(BUILDING_MESS_HALL)->size;
            building_construction_offset_start_from_orientation(&left, &top, size);
            if (map_tiles_are_clear(left, top, size, TERRAIN_ALL, 1)) {
                drag d = { x, y, x, y };
                build(BUILDING_MESS_HALL, &d);
            }
        }
    }
}

// Loads the city and gets it ready for the tool
static int load_city_for(building_type type)
{
    if (!load_city()) {
        return 0;
    }
    if (building_is_fort(type)) {
        add_mess_hall();
    } else if (type == BUILDING_HIPPODROME) {
        int x, y;
        if (!pick_hippodrome_site(0, &x, &y)) {
            clear_hippodrome_site();
        }
    }
    return 1;
}

static int compare_mouse(const char *name, const char *when, const sample *expected)
{
    static sample current;
    take_sample(&current);
    if (is_same_sample(&current, expected)) {
        return 1;
    }
    for (int i = 0; i < current.num_pieces; i++) {
        if (current.piece[i] != expected->piece[i]) {
            printf("  %s differs in the piece created at file_io.c line %d\n", when, current.line[i]);
        }
    }
    if (current.routes != expected->routes) {
        printf("  %s differs in the passability grids\n", when);
    }
    printf("MOUSE %s: shared and lone drags differ %s\n", name, when);
    return 0;
}

static int check_build_commands(void)
{
    static sample direct, direct_later;
    int compared = 0, failed = 0, confirmations = 0, untested = 0;
    for (int i = 0; i < COUNT_OF(TOOLS); i++) {
        const tool *t = &TOOLS[i];
        building_construction_question confirmed = BUILDING_CONSTRUCTION_ASK_NOTHING;
        if (t->area == ON_BRIDGE) {
            confirmed = BUILDING_CONSTRUCTION_ASK_DELETE_BRIDGE;
        } else if (t->area == ON_RUBBLE) {
            confirmed = BUILDING_CONSTRUCTION_ASK_REPAIR;
        }
        int built = 0;
        seed = options->clock_seed * 6151u + i * 131u;
        for (int n = 0; n < BUILD_CANDIDATES && built < DRAGS_PER_TOOL; n++) {
            if (!load_city_for(t->type)) {
                return -1;
            }
            if (!building_menu_is_enabled(t->type)) {
                break;
            }
            int x, y;
            int turn = pick(4);
            if (building_is_fort(t->type)) {
                if (!pick_fort_site(turn, &x, &y)) {
                    continue;
                }
            } else if (t->type == BUILDING_HIPPODROME) {
                turn = 0; // the way the sites are searched
                if (!pick_hippodrome_site(pick(20), &x, &y) && !pick_hippodrome_site(0, &x, &y)) {
                    break;
                }
            } else if (!pick_anchor(t->area, &x, &y) &&
                (t->area != NEAR_BUILDINGS || !pick_anchor(ON_OPEN_LAND, &x, &y))) {
                break;
            }
            drag d, other_drag;
            random_drag(t, x, y, &d);
            const tool *other = &TOOLS[PARTNER_TOOLS[n % COUNT_OF(PARTNER_TOOLS)]];
            random_drag(other, d.x0, d.y0, &other_drag);
            building_rotation_settings rotation = { turn, pick(4), 1 + pick(2) };
            uint64_t before = hash_map();
            build_with(DIRECTLY, t, &d, &rotation, confirmed, 0, 0);
            if (hash_map() == before) {
                continue;
            }
            take_sample(&direct);
            for (int tick = 0; tick < AFTER_TICKS; tick++) {
                run_tick();
            }
            take_sample(&direct_later);

            if (!load_city_for(t->type)) {
                return -1;
            }
            int same = build_with(AS_A_COMMAND, t, &d, &rotation, confirmed, other, &other_drag);
            same = compare(t->name, "straight away", &direct) && same;
            for (int tick = 0; tick < AFTER_TICKS; tick++) {
                run_tick();
            }
            same = compare(t->name, "later", &direct_later) && same;
            if (!same) {
                printf("BUILD %s: drag (%d,%d)-(%d,%d) rotation %d %d %d\n", t->name, d.x0, d.y0, d.x1, d.y1,
                    rotation.rotation, rotation.variant, rotation.road_orientation);
                failed++;
            }
            built++;
            compared++;

            if (confirmed) {
                // without the yes, the command has to leave what was asked about alone
                if (!load_city()) {
                    return -1;
                }
                build_with(AS_A_COMMAND, t, &d, &rotation, BUILDING_CONSTRUCTION_ASK_NOTHING, other, &other_drag);
                take_sample(&direct_later);
                if (is_same_sample(&direct_later, &direct)) {
                    printf("BUILD %s: the confirmation made no difference\n", t->name);
                } else {
                    confirmations++;
                }
            }
            fflush(stdout);
        }
        printf("BUILD %s: %d drags compared%s\n", t->name, built,
            building_menu_is_enabled(t->type) ? "" : " (not in this city's menu)");
        if (!built) {
            untested++;
        }
    }

    // Commands nobody's game would send must be refused without a trace
    if (!load_city()) {
        return -1;
    }
    int width, height;
    map_grid_size(&width, &height);
    int tile = map_grid_offset(width / 2, height / 2);
    int outside = map_grid_offset(0, 0) - 3;
    game_command good = { GAME_COMMAND_BUILD, { BUILDING_ROAD, tile, tile, 0, 0, 1, 0 } };
    static const struct {
        int arg;
        int value;
    } BAD[] = {
        { GAME_COMMAND_BUILD_TYPE, -1 }, { GAME_COMMAND_BUILD_TYPE, BUILDING_NONE },
        { GAME_COMMAND_BUILD_TYPE, BUILDING_TYPE_MAX }, { GAME_COMMAND_BUILD_TYPE, 1000000 },
        { GAME_COMMAND_BUILD_TYPE, BUILDING_BURNING_RUIN },
        { GAME_COMMAND_BUILD_START, -1 }, { GAME_COMMAND_BUILD_START, 0 },
        { GAME_COMMAND_BUILD_START, GRID_SIZE * GRID_SIZE }, { GAME_COMMAND_BUILD_START, 0x7fffffff },
        { GAME_COMMAND_BUILD_END, -1 }, { GAME_COMMAND_BUILD_END, GRID_SIZE * GRID_SIZE },
        { GAME_COMMAND_BUILD_ROTATION, -1 }, { GAME_COMMAND_BUILD_ROTATION, 4 },
        { GAME_COMMAND_BUILD_VARIANT, -1 }, { GAME_COMMAND_BUILD_VARIANT, 64 },
        { GAME_COMMAND_BUILD_ROAD_ORIENTATION, 0 }, { GAME_COMMAND_BUILD_ROAD_ORIENTATION, 3 },
        { GAME_COMMAND_BUILD_CONFIRMED, -1 }, { GAME_COMMAND_BUILD_CONFIRMED, BUILDING_CONSTRUCTION_ASK_MAX },
    };
    static sample untouched, current;
    take_sample(&untouched);
    int refused = 0;
    building_construction_set_shared(1);
    for (int i = 0; i <= COUNT_OF(BAD); i++) {
        game_command command = good;
        if (i < COUNT_OF(BAD)) {
            command.args[BAD[i].arg] = BAD[i].value;
        } else {
            command.args[GAME_COMMAND_BUILD_START] = outside;
        }
        int accepted = game_command_execute(&command);
        take_sample(&current);
        if (accepted || !is_same_sample(&current, &untouched)) {
            printf("BUILD bad command %d: %s\n", i, accepted ? "accepted" : "left a trace");
            failed++;
        } else {
            refused++;
        }
    }
    building_construction_set_shared(0);

    // Any tool on any two tiles, whatever is there: nothing may crash, and what is refused leaves no trace
    int random_accepted = 0, random_traces = 0;
    for (int n = 0; n < RANDOM_COMMANDS; n++) {
        if (n % RANDOM_COMMANDS_PER_CITY == 0) {
            if (!load_city()) {
                return -1;
            }
            building_construction_set_shared(1);
        }
        drag d;
        const tool *t = &TOOLS[pick(COUNT_OF(TOOLS))];
        random_drag(t, 2 + pick(width - 8), 2 + pick(height - 8), &d);
        game_command command = { GAME_COMMAND_BUILD, { 0, map_grid_offset(d.x0, d.y0),
            map_grid_offset(d.x1, d.y1), pick(4), pick(64), 1 + pick(2), pick(BUILDING_CONSTRUCTION_ASK_MAX) } };
        command.args[GAME_COMMAND_BUILD_TYPE] = pick(4) ? t->type : pick(BUILDING_TYPE_MAX);
        take_sample(&untouched);
        if (game_command_execute(&command)) {
            random_accepted++;
        } else {
            take_sample(&current);
            if (!is_same_sample(&current, &untouched)) {
                for (int i = 0; i < current.num_pieces; i++) {
                    if (current.piece[i] != untouched.piece[i]) {
                        printf("  differs in the piece created at file_io.c line %d\n", current.line[i]);
                    }
                }
                printf("BUILD random command %d (type %d) was refused but left a trace\n", n,
                    command.args[GAME_COMMAND_BUILD_TYPE]);
                random_traces++;
            }
        }
        run_tick();
    }
    building_construction_set_shared(0);
    failed += random_traces;

    printf("headless: %d builds compared, %d tools not tested, %d confirmations mattered, "
        "%d of %d bad commands refused, %d of %d random commands built something, %d failures\n",
        compared, untested, confirmations, refused, COUNT_OF(BAD) + 1, random_accepted, RANDOM_COMMANDS, failed);
    fflush(stdout);
    return failed;
}

typedef struct {
    const char *name;
    building_type type;
    int part; // which fifth-by-fifth block of a hippodrome the animal rests in
} animal_case;

static const animal_case ANIMAL_CASES[] = {
    { "prefecture", BUILDING_PREFECTURE, 0 },
    { "warehouse", BUILDING_WAREHOUSE, 0 },
    { "reservoir", BUILDING_DRAGGABLE_RESERVOIR, 0 },
    { "hippodrome", BUILDING_HIPPODROME, 2 },
};

// A resting animal is only asked to move next to the building, to a tile picked by terrain alone.
// Next to a cliff it can be sent where it cannot walk, again and again, and between rocks and trees
// it is not asked at all. Both happen to a lone player too
static int can_leave_site(const animal_case *a, int x, int y)
{
    int size = 3;
    if (a->type == BUILDING_DRAGGABLE_RESERVOIR) {
        x--;
        y--;
    } else {
        size = a->type == BUILDING_WAREHOUSE ? 3 : building_properties_for_type(a->type)->size;
        building_construction_offset_start_from_orientation(&x, &y, size);
        x += size * a->part;
    }
    const int *deltas = map_grid_adjacent_offsets(size);
    int open = 0;
    for (int i = 0; i < size * 4; i++) {
        int tile = map_grid_offset(x, y) + deltas[i];
        // the tiles an animal is never sent to
        if (map_terrain_is(tile, TERRAIN_TREE | TERRAIN_ROCK | TERRAIN_WATER | TERRAIN_BUILDING |
            TERRAIN_SHRUB | TERRAIN_MARSHLAND)) {
            continue;
        }
        if (map_terrain_is(tile, TERRAIN_NOT_CLEAR)) {
            return 0;
        }
        open++;
    }
    return open > 0;
}

static unsigned int add_resting_sheep(int x, int y)
{
    figure *f = figure_create(FIGURE_SHEEP, x, y, DIR_0_TOP);
    f->action_state = FIGURE_ACTION_196_HERD_ANIMAL_AT_REST;
    return f->id;
}

static int build_here(building_type type, int grid_offset, int *built)
{
    game_command command = { GAME_COMMAND_BUILD, { type, grid_offset, grid_offset, 0, 0, 1, 0 } };
    uint64_t before = hash_map();
    int result = game_command_execute(&command);
    *built = hash_map() != before;
    return result;
}

// A build over resting sheep places nothing, but asks them to move, the same way on every machine
static int check_animals(void)
{
    static sample plain, with_preview;
    int tested = 0, failed = 0;
    for (int i = 0; i < COUNT_OF(ANIMAL_CASES); i++) {
        const animal_case *a = &ANIMAL_CASES[i];
        seed = options->clock_seed * 4099u + i;
        int x = 0, y = 0, found = 0;
        if (!load_city_for(a->type)) {
            return -1;
        }
        for (int n = 0; n < ANIMAL_SITES && !found; n++) {
            if (!building_menu_is_enabled(a->type) ||
                !(a->part ? pick_hippodrome_site(n, &x, &y) : pick_anchor(ON_OPEN_LAND, &x, &y))) {
                break;
            }
            if (!can_leave_site(a, x, y)) {
                continue;
            }
            building_construction_set_shared(1);
            int built;
            build_here(a->type, map_grid_offset(x, y), &built);
            building_construction_set_shared(0);
            found = built;
        }
        if (!found) {
            printf("BUILD animals under a %s: not tested, found no site\n", a->name);
            continue;
        }
        tested++;
        int grid_offset = map_grid_offset(x, y);
        int sheep_x = x, sheep_y = y;
        if (a->part) {
            building_construction_offset_start_from_orientation(&sheep_x, &sheep_y, 5);
            sheep_x += 5 * a->part;
        }
        int ok = 1;
        for (int preview = 0; preview < 2; preview++) {
            if (!load_city_for(a->type)) {
                return -1;
            }
            unsigned int id = add_resting_sheep(sheep_x, sheep_y);
            building_construction_set_shared(1);
            if (preview) {
                drag d = { x - 1, y - 1, x + 2, y + 2 };
                start_drag(BUILDING_ROAD, &d);
            }
            // pointing at it must not move it
            figure_animal_try_nudge_at(grid_offset, map_grid_offset(sheep_x, sheep_y), 5);
            if (figure_get(id)->action_state != FIGURE_ACTION_196_HERD_ANIMAL_AT_REST) {
                printf("BUILD animals under a %s: pointing moved the sheep in a shared city\n", a->name);
                ok = 0;
            }
            int built;
            int result = build_here(a->type, grid_offset, &built);
            if (built || !result || figure_get(id)->action_state != FIGURE_ACTION_197_HERD_ANIMAL_MOVING) {
                printf("BUILD animals under a %s: returned %d, built %d, sheep action %d\n", a->name,
                    result, built, figure_get(id)->action_state);
                ok = 0;
            }
            if (preview) {
                building_construction_lift_preview();
                take_sample(&with_preview);
                building_construction_redraw_preview();
                building_construction_cancel();
                building_construction_clear_type();
            } else {
                take_sample(&plain);
            }
            building_construction_set_shared(0);
        }
        if (!is_same_sample(&plain, &with_preview)) {
            printf("BUILD animals under a %s: differs with a preview on the map\n", a->name);
            ok = 0;
        }
        building_construction_set_shared(1);
        int built = 0, tries = 0;
        for (; tries < ANIMAL_TRIES && !built; tries++) {
            for (int tick = 0; tick < TICKS_BETWEEN_TRIES; tick++) {
                run_tick();
            }
            build_here(a->type, grid_offset, &built);
        }
        building_construction_set_shared(0);
        if (!built) {
            printf("BUILD animals under a %s: still nothing built after %d tries\n", a->name, tries);
            ok = 0;
        } else {
            printf("BUILD animals under a %s: moved, built on try %d\n", a->name, tries);
        }
        failed += !ok;
    }
    printf("headless: %d builds over resting animals tested, %d failures\n", tested, failed);
    fflush(stdout);
    return failed;
}

typedef enum {
    SAY_NOTHING,
    SAY_YES,
    SAY_NO
} popup_answer;

typedef struct {
    int x, y;
} point;

static struct {
    game_command command;
    int count;
} issued;

static void keep_command(const game_command *command)
{
    issued.command = *command;
    issued.count++;
}

// One frame of the real game: windows are drawn and handle the mouse
static void frame(void)
{
    now += 100;
    time_set_millis(now);
    window_draw(0);
}

static void click_at(int x, int y)
{
    mouse_set_position(x, y);
    frame();
    mouse_set_left_down(1);
    frame();
    mouse_set_left_down(0);
    frame();
}

// The middle of the pixels that point at a tile
static int find_on_screen(int x, int y, point *p)
{
    int grid_offset = map_grid_offset(x, y);
    int left, top, width, height;
    city_view_get_viewport(&left, &top, &width, &height);
    long sum_x = 0, sum_y = 0, count = 0;
    for (int py = top + 100; py < top + height - 20; py += 3) {
        for (int px = left + 140; px < left + width - 20; px += 3) {
            view_tile view;
            if (city_view_pixels_to_view_tile(px, py, &view) &&
                city_view_tile_to_grid_offset(&view) == grid_offset) {
                sum_x += px;
                sum_y += py;
                count++;
            }
        }
    }
    if (!count) {
        return 0;
    }
    p->x = (int) (sum_x / count);
    p->y = (int) (sum_y / count);
    return 1;
}

/**
 * Drags the tool over the city with the mouse and answers whatever the game asks.
 * @return 0 if the drag could not be made on this screen, -1 if the question stayed open, 1 otherwise
 */
static int use_mouse(building_type type, const drag *d, popup_answer answer, int *asked)
{
    *asked = 0;
    window_city_show();
    building_rotation_reset_rotation();
    building_construction_set_type(type, 0);
    city_view_go_to_grid_offset(map_grid_offset((d->x0 + d->x1) / 2, (d->y0 + d->y1) / 2));
    mouse_set_position(screen_width() / 3, screen_height() / 2);
    frame();
    point from, to;
    if (!find_on_screen(d->x0, d->y0, &from) || !find_on_screen(d->x1, d->y1, &to)) {
        building_construction_clear_type();
        return 0;
    }
    mouse_set_position(from.x, from.y);
    frame();
    mouse_set_left_down(1);
    frame();
    mouse_set_position(to.x, to.y);
    frame();
    frame();
    mouse_set_left_down(0);
    frame();
    if (building_construction_in_progress()) {
        building_construction_cancel();
        building_construction_clear_type();
        window_city_show();
        return -2;
    }
    if (window_is(WINDOW_POPUP_DIALOG)) {
        *asked = 1;
        frame();
        // the OK and cancel buttons of the dialog
        int button_x = answer == SAY_NO ? 256 : 192;
        click_at(screen_dialog_offset_x() + 80 + button_x + 19, screen_dialog_offset_y() + 90 + 100 + 13);
        for (int i = 0; i < 5; i++) {
            frame();
        }
    }
    int answered = !window_is(WINDOW_POPUP_DIALOG);
    mouse_set_position(screen_width() / 3, screen_height() / 2);
    building_construction_cancel();
    building_construction_clear_type();
    window_city_show();
    return answered ? 1 : -1;
}

typedef struct {
    const char *name;
    building_type type;
    drag_area area; // where the drag is made, unless it goes around a kind of building
    int length;
    int (*around)(const building *b);
} interface_case;

static int is_fort_to_clear(const building *b)
{
    return building_is_fort(b->type);
}

static int is_monument_to_clear(const building *b)
{
    return building_monument_is_monument(b) && !building_monument_type_is_mini_monument(b->type);
}

static const interface_case INTERFACE_CASES[] = {
    { "road", BUILDING_ROAD, NEAR_BUILDINGS, 6 },
    { "house", BUILDING_HOUSE_VACANT_LOT, NEAR_BUILDINGS, 3 },
    { "reservoir", BUILDING_DRAGGABLE_RESERVOIR, NEAR_BUILDINGS, 6 },
    { "prefecture", BUILDING_PREFECTURE, ON_OPEN_LAND, 0 },
    { "fort", BUILDING_FORT_LEGIONARIES, ON_OPEN_LAND, 0 },
    { "hippodrome", BUILDING_HIPPODROME, ON_OPEN_LAND, 0 },
    { "clear land", BUILDING_CLEAR_LAND, NEAR_BUILDINGS, 3 },
    { "clear fort", BUILDING_CLEAR_LAND, NEAR_BUILDINGS, 1, is_fort_to_clear },
    { "clear monument", BUILDING_CLEAR_LAND, NEAR_BUILDINGS, 1, is_monument_to_clear },
    { "clear bridge", BUILDING_CLEAR_LAND, ON_BRIDGE, 1 },
    { "repair", BUILDING_REPAIR_LAND, ON_RUBBLE, 2 },
};

// Clearing a fort or a monument needs one to be there, so one is put up first
static int load_city_for_case(const interface_case *c)
{
    building_type needed = c->type;
    if (c->around == is_fort_to_clear) {
        needed = BUILDING_FORT_LEGIONARIES;
    } else if (c->around == is_monument_to_clear) {
        needed = BUILDING_HIPPODROME;
    }
    if (!load_city_for(needed)) {
        return 0;
    }
    if (c->around && building_menu_is_enabled(needed)) {
        int x, y;
        seed = options->clock_seed;
        if (needed == BUILDING_FORT_LEGIONARIES ? pick_fort_site(0, &x, &y) : pick_hippodrome_site(0, &x, &y)) {
            drag d = { x, y, x, y };
            build(needed, &d);
            run_tick();
        }
    }
    // A message that pops up during the drag takes the mouse button with it, so let them all out now
    for (int i = 0; i < MESSAGE_FRAMES; i++) {
        city_message_process_queue();
    }
    window_city_show();
    return 1;
}

static int pick_interface_drag(const interface_case *c, int n, drag *d)
{
    int x, y;
    if (c->around) {
        for (int i = 1; i < building_count(); i++) {
            const building *b = building_get(i);
            // one that was only just put up still counts as new
            if ((b->state == BUILDING_STATE_IN_USE || b->state == BUILDING_STATE_CREATED) &&
                !b->prev_part_building_id && c->around(b) && !n--) {
                d->x0 = b->x;
                d->y0 = b->y;
                d->x1 = b->x + c->length;
                d->y1 = b->y + c->length;
                return 1;
            }
        }
        return 0;
    }
    if (c->type == BUILDING_FORT_LEGIONARIES) {
        if (!pick_fort_site(0, &x, &y)) {
            return 0;
        }
    } else if (c->type == BUILDING_HIPPODROME) {
        if (!pick_hippodrome_site(n, &x, &y)) {
            return 0;
        }
    } else if (!pick_anchor(c->area, &x, &y) &&
        (c->area != NEAR_BUILDINGS || !pick_anchor(ON_OPEN_LAND, &x, &y))) {
        return 0;
    }
    tool t = { c->name, c->type, c->length, c->area };
    random_drag(&t, x, y, d);
    return 1;
}

// A drag made with the mouse in a shared city ends up like the same one made by a lone player
static int check_interface(void)
{
    static sample before, lone, lone_later, shared;
    int compared = 0, failed = 0, popups = 0;
    for (int i = 0; i < COUNT_OF(INTERFACE_CASES); i++) {
        const interface_case *c = &INTERFACE_CASES[i];
        seed = options->clock_seed * 2053u + i * 97u;
        int done = 0, unseen = 0;
        for (int n = 0; n < INTERFACE_CANDIDATES && !done; n++) {
            if (!load_city_for_case(c)) {
                return -1;
            }
            if (!building_menu_is_enabled(c->type)) {
                break;
            }
            drag d;
            if (!pick_interface_drag(c, n, &d)) {
                if (c->around || c->type == BUILDING_HIPPODROME) {
                    break;
                }
                continue;
            }
            unsigned int next_seed = seed;
            for (popup_answer answer = SAY_YES; answer <= SAY_NO; answer++) {
                if (!load_city_for_case(c)) {
                    return -1;
                }
                take_sample(&before);
                // how many routes were searched is only counted, and a lone player's preview searches too
                uint8_t counted[ROUTE_COUNTERS_SIZE];
                buffer counters;
                buffer_init(&counters, counted, ROUTE_COUNTERS_SIZE);
                map_routing_save_state(&counters);
                // pointing at animals moves them for a lone player only
                figure_animal_set_nudge_allowed(0);
                int asked;
                int result = use_mouse(c->type, &d, answer, &asked);
                figure_animal_set_nudge_allowed(1);
                if (!result) {
                    unseen++;
                    break;
                }
                buffer_reset(&counters);
                map_routing_load_state(&counters);
                take_sample(&lone);
                if (is_same_sample(&lone, &before) && !asked) {
                    break;
                }
                for (int tick = 0; tick < AFTER_TICKS; tick++) {
                    run_tick();
                }
                take_sample(&lone_later);

                if (!load_city_for_case(c)) {
                    return -1;
                }
                take_sample(&before);
                buffer_reset(&counters);
                map_routing_save_state(&counters);
                building_construction_set_shared(1);
                game_command_set_handler(keep_command);
                issued.count = 0;
                int shared_asked;
                int shared_result = use_mouse(c->type, &d, answer, &shared_asked);
                game_command_set_handler(0);
                int ok = 1;
                take_sample(&shared);
                if (result == -2 || shared_result == -2) {
                    printf("MOUSE %s: letting go of the button did not end the drag\n", c->name);
                    ok = 0;
                }
                if (result == -1 || shared_result == -1) {
                    printf("MOUSE %s: the question stayed open\n", c->name);
                    ok = 0;
                }
                if (shared_asked != asked) {
                    printf("MOUSE %s: asked %d alone, %d in a shared city\n", c->name, asked, shared_asked);
                    ok = 0;
                }
                if (issued.count != 1) {
                    printf("MOUSE %s: %d commands issued\n", c->name, issued.count);
                    ok = 0;
                }
                if (!is_same_sample(&shared, &before)) {
                    for (int piece = 0; piece < shared.num_pieces; piece++) {
                        if (shared.piece[piece] != before.piece[piece]) {
                            printf("  changed the piece created at file_io.c line %d\n", shared.line[piece]);
                        }
                    }
                    printf("MOUSE %s: the city changed before the command arrived\n", c->name);
                    ok = 0;
                }
                if (issued.count) {
                    game_command_execute(&issued.command);
                }
                building_construction_set_shared(0);
                buffer_reset(&counters);
                map_routing_load_state(&counters);
                ok = compare_mouse(c->name, "straight away", &lone) && ok;
                for (int tick = 0; tick < AFTER_TICKS; tick++) {
                    run_tick();
                }
                ok = compare_mouse(c->name, "later", &lone_later) && ok;
                if (!ok) {
                    printf("MOUSE %s: drag (%d,%d)-(%d,%d) answer %s\n", c->name, d.x0, d.y0, d.x1, d.y1,
                        !asked ? "not asked" : (answer == SAY_YES ? "yes" : "no"));
                    failed++;
                }
                compared++;
                done = 1;
                if (!asked) {
                    break;
                }
                popups++;
            }
            seed = next_seed;
            fflush(stdout);
        }
        if (!done) {
            printf("MOUSE %s: not tested%s%s\n", c->name,
                building_menu_is_enabled(c->type) ? "" : " (not in this city's menu)",
                unseen ? " (drag off the screen)" : "");
        }
    }
    printf("headless: %d mouse drags compared, %d answered questions, %d failures\n", compared, popups, failed);
    fflush(stdout);
    return failed;
}

static struct {
    game_command command[MAX_PLAY_COMMANDS];
    int count;
    char log[400];
} played;

static void queue_command(const game_command *command)
{
    if (played.count < MAX_PLAY_COMMANDS) {
        played.command[played.count++] = *command;
    }
}

static void note(const char *what, int a, int b)
{
    size_t length = strlen(played.log);
    snprintf(played.log + length, sizeof(played.log) - length, " %s %d,%d;", what, a, b);
}

// A key that builds, turns the map or acts on what the mouse points at
static void press_random_key(void)
{
    static const key_type OTHER[] = { KEY_TYPE_HOME, KEY_TYPE_END, KEY_TYPE_SPACE, KEY_TYPE_LEFTBRACKET,
        KEY_TYPE_RIGHTBRACKET, KEY_TYPE_DELETE };
    static const key_modifier_type MODIFIERS[] = { KEY_MOD_NONE, KEY_MOD_NONE, KEY_MOD_NONE, KEY_MOD_SHIFT,
        KEY_MOD_CTRL, KEY_MOD_ALT };
    key_type key = pick(4) ? KEY_TYPE_A + pick(KEY_TYPE_Z - KEY_TYPE_A + 1) : OTHER[pick(COUNT_OF(OTHER))];
    key_modifier_type modifiers = MODIFIERS[pick(COUNT_OF(MODIFIERS))];
    note("key", key, modifiers);
    hotkey_key_pressed(key, modifiers, 0);
    frame();
    hotkey_key_released(key, modifiers);
    frame();
}

static void random_point(int *x, int *y)
{
    int left, top, width, height;
    city_view_get_viewport(&left, &top, &width, &height);
    *x = clamp(left + width / 2 + pick(2 * PLAY_REACH + 1) - PLAY_REACH, left + width - 2);
    *y = clamp(top + height / 2 + pick(2 * PLAY_REACH + 1) - PLAY_REACH, top + height - 2);
}

// Moves, drags, keys and answers as a player holding a build tool might make them
static void random_play(void)
{
    int x, y;
    random_point(&x, &y);
    mouse_set_position(x, y);
    frame();
    if (!pick(3)) {
        press_random_key();
    }
    int info = !pick(6);
    if (info) { // put the tool away and look at what is there instead
        building_construction_cancel();
        building_construction_clear_type();
        note("look at", x, y);
        mouse_set_right_down(1);
        frame();
        mouse_set_right_down(0);
        frame();
        for (int i = pick(4); i > 0; i--) {
            random_point(&x, &y);
            note("click", x, y);
            click_at(x, y);
        }
        return;
    }
    note("press", x, y);
    mouse_set_left_down(1);
    frame();
    for (int i = pick(4); i > 0; i--) {
        random_point(&x, &y);
        note("move", x, y);
        mouse_set_position(x, y);
        frame();
        if (!pick(5)) {
            press_random_key();
        }
        if (!pick(8)) {
            note("wheel", x, y);
            mouse_set_scroll(pick(2) ? SCROLL_DOWN : SCROLL_UP);
            frame();
        }
    }
    if (!pick(8)) {
        note("right click", x, y);
        mouse_set_right_down(1);
        frame();
        mouse_set_right_down(0);
        frame();
    }
    mouse_set_left_down(0);
    frame();
    if (window_is(WINDOW_POPUP_DIALOG)) {
        int yes = pick(2);
        note("answer", yes, 0);
        frame();
        click_at(screen_dialog_offset_x() + 80 + (yes ? 192 : 256) + 19, screen_dialog_offset_y() + 90 + 100 + 13);
    }
}

// Drags a road across open land with the mouse, leaving the button held. x and y get where it ends.
static int hold_road_drag(int *x, int *y)
{
    for (int attempt = 0; attempt < INTERFACE_CANDIDATES; attempt++) {
        int tile_x, tile_y;
        if (!pick_anchor(ON_OPEN_LAND, &tile_x, &tile_y)) {
            break;
        }
        window_city_show();
        building_construction_set_type(BUILDING_ROAD, 0);
        city_view_go_to_grid_offset(map_grid_offset(tile_x, tile_y));
        mouse_set_position(screen_width() / 3, screen_height() / 2);
        frame();
        point from, to;
        if (!find_on_screen(tile_x, tile_y, &from) || !find_on_screen(tile_x + 3, tile_y, &to)) {
            continue;
        }
        mouse_set_position(from.x, from.y);
        frame();
        mouse_set_left_down(1);
        frame();
        mouse_set_position(to.x, to.y);
        frame();
        if (building_construction_in_progress()) {
            *x = to.x;
            *y = to.y;
            return 1;
        }
        mouse_set_left_down(0);
        frame();
    }
    return 0;
}

// What a shared city changes must not reach the settings saved by the player who joined it
static int check_own_settings(void)
{
    int speed = setting_game_speed();
    int savings = setting_personal_savings_for_mission(1);
    int shared_speed = speed == 100 ? 90 : 100;
    int failed = 0;

    setting_keep_own_progress();
    setting_set_game_speed(shared_speed);
    setting_set_personal_savings_for_mission(1, savings + 500);
    setting_keep_own_progress(); // as when the host sends the city again
    // quitting in the middle of a game saves the settings
    settings_save();
    if (setting_game_speed() != shared_speed || setting_personal_savings_for_mission(1) != savings + 500) {
        printf("SETTINGS: the shared city lost its own values\n");
        failed++;
    }
    setting_restore_own_rules();
    if (setting_game_speed() != speed || setting_personal_savings_for_mission(1) != savings) {
        printf("SETTINGS: leaving a shared city did not give the player's own back\n");
        failed++;
    }
    settings_load();
    if (setting_game_speed() != speed || setting_personal_savings_for_mission(1) != savings) {
        printf("SETTINGS: quitting during a shared city saved its values\n");
        failed++;
    }
    printf("headless: own settings kept apart from a shared city, %d failures\n", failed);
    return failed;
}

/**
 * Time runs while a player of a shared city drags, so things happen meanwhile. A message waits for
 * the drag to end, and a window that opens anyway leaves no drag behind to build with the next click.
 */
static int check_interrupted_drag(void)
{
    if (!load_city()) {
        return -1;
    }
    if (!building_menu_is_enabled(BUILDING_ROAD)) {
        printf("DRAG: not tested (no roads in this city's menu)\n");
        return 0;
    }
    int x, y, failed = 0;
    seed = options->clock_seed * 4099u;
    for (int i = 0; i < MESSAGE_FRAMES; i++) {
        city_message_process_queue();
    }
    window_city_show();
    int alerts = config_get(CONFIG_UI_MESSAGE_ALERTS);
    config_set(CONFIG_UI_MESSAGE_ALERTS, 0);
    building_construction_set_shared(1);
    game_command_set_handler(queue_command);

    int started = hold_road_drag(&x, &y);
    played.count = 0;
    building_construction_lift_preview();
    city_message_post(1, MESSAGE_ROME_RAISES_WAGES, 0, 0);
    building_construction_redraw_preview();
    for (int i = 0; i < 20; i++) {
        frame();
    }
    if (!window_is(WINDOW_CITY) || !building_construction_in_progress()) {
        printf("DRAG: a message interrupted the drag\n");
        failed++;
    }
    window_city_show();
    mouse_set_left_down(0);
    frame();
    int builds = 0;
    for (int i = 0; i < played.count; i++) {
        builds += played.command[i].type == GAME_COMMAND_BUILD;
    }
    for (int i = 0; i < MESSAGE_FRAMES && window_is(WINDOW_CITY); i++) {
        frame();
    }
    if (builds != 1 || window_is(WINDOW_CITY)) {
        printf("DRAG: letting go issued %d builds and %s the waiting message\n", builds,
            window_is(WINDOW_CITY) ? "did not show" : "showed");
        failed++;
    }

    started &= hold_road_drag(&x, &y);
    window_message_list_show();
    frame();
    mouse_set_left_down(0);
    frame();
    played.count = 0;
    window_city_show();
    frame();
    mouse_set_position(x - 90, y + 60);
    frame();
    int still_dragging = building_construction_in_progress();
    if (still_dragging || played.count || building_construction_type() != BUILDING_ROAD) {
        printf("DRAG: after a window took the release: dragging %d, %d commands, tool %d\n", still_dragging,
            played.count, building_construction_type());
        failed++;
    }

    if (!started) {
        printf("DRAG: holding the button started no drag\n");
        failed++;
    }

    building_construction_cancel();
    building_construction_clear_type();
    game_command_set_handler(0);
    building_construction_set_shared(0);
    config_set(CONFIG_UI_MESSAGE_ALERTS, alerts);
    printf("headless: 2 interrupted drags tested, %d failures\n", failed);
    fflush(stdout);
    return failed;
}

/**
 * Showing where a building's walkers go, for the player who has that option on, searches routes
 * for one screen only, so it may not change the city.
 */
static int check_roaming_paths(void)
{
    static sample before, after;
    if (!load_city()) {
        return -1;
    }
    int shown = config_get(CONFIG_UI_SHOW_ROAMING_PATH);
    config_set(CONFIG_UI_SHOW_ROAMING_PATH, 1);
    take_sample(&before);
    int walked = 0, failed = 0;
    for (int id = 1; id < building_count(); id++) {
        building *b = building_get(id);
        if (b->state != BUILDING_STATE_IN_USE || b->prev_part_building_id) {
            continue;
        }
        figure_roamer_preview_reset_building_types();
        figure_roamer_preview_create(b->type, b->x, b->y);
        int tiles = 0;
        for (int i = 0; i < GRID_SIZE * GRID_SIZE; i++) {
            int passages = figure_roamer_preview_get_frequency(i);
            tiles += passages > 0 && passages <= FIGURE_ROAMER_PREVIEW_MAX_PASSAGES;
        }
        if (!tiles) {
            continue;
        }
        walked++;
        take_sample(&after);
        if (!is_same_sample(&before, &after)) {
            for (int piece = 0; piece < after.num_pieces; piece++) {
                if (after.piece[piece] != before.piece[piece]) {
                    printf("  changed the piece created at file_io.c line %d\n", after.line[piece]);
                }
            }
            printf("ROAMING building %d type %d: showing its walkers changed the city\n", id, b->type);
            failed++;
            before = after;
        }
    }
    figure_roamer_preview_reset_building_types();
    config_set(CONFIG_UI_SHOW_ROAMING_PATH, shown);
    if (walked) {
        printf("headless: walkers' paths shown for %d buildings, %d changed the city\n", walked, failed);
    } else {
        printf("headless: walkers' paths not tested (no building here has walkers)\n");
    }
    fflush(stdout);
    return failed;
}

/**
 * Buildings keep their animation frame where bridges keep their shape, and a frame depends on
 * what a player has had on screen, so it may not change how many bridges scenario events count.
 */
static int check_bridge_count(void)
{
    if (!load_city()) {
        return -1;
    }
    int low = building_count_bridges(0);
    int ship = building_count_bridges(1);
    int failed = 0;
    // the first frame has the value of a low bridge's ramp, the seventh that of a ship bridge's
    for (int frame = 1; frame <= 7; frame += 6) {
        for (int grid_offset = 0; grid_offset < GRID_SIZE * GRID_SIZE; grid_offset++) {
            if (map_building_at(grid_offset) && !map_is_bridge(grid_offset)) {
                map_sprite_animation_set(grid_offset, frame);
            }
        }
        failed += building_count_bridges(0) != low || building_count_bridges(1) != ship;
    }
    printf("headless: %d low and %d ship bridges counted, %d failures with other buildings animated\n",
        low, ship, failed);
    fflush(stdout);
    return failed;
}

/**
 * Plays with every tool of the build menu through the mouse and keys in a shared city, where
 * nothing may change the city but the commands this issues.
 */
static int check_random_play(void)
{
    static sample before, after;
    int tools = 0, plays = 0, commands = 0, applied = 0, failed = 0;
    for (building_type type = BUILDING_NONE + 1; type < BUILDING_TYPE_MAX; type++) {
        if (!load_city()) {
            return -1;
        }
        if (!building_menu_is_enabled(type)) {
            continue;
        }
        tools++;
        for (int i = 0; i < MESSAGE_FRAMES; i++) {
            city_message_process_queue();
        }
        building_construction_set_shared(1);
        game_command_set_handler(queue_command);
        seed = options->clock_seed * 6151u + type * 131u;
        for (int n = 0; n < PLAYS_PER_TOOL; n++) {
            window_city_show();
            int x, y;
            if (pick_anchor(pick(4) ? NEAR_BUILDINGS : ON_OPEN_LAND, &x, &y)) {
                city_view_go_to_grid_offset(map_grid_offset(x, y));
            }
            frame();
            take_sample(&before);
            // previews search routes, which is only counted
            uint8_t counted[ROUTE_COUNTERS_SIZE];
            buffer counters;
            buffer_init(&counters, counted, ROUTE_COUNTERS_SIZE);
            map_routing_save_state(&counters);
            played.count = 0;
            played.log[0] = 0;
            building_construction_set_type(type, 0);
            random_play();
            // put everything away, as closing the windows and dropping the tool would
            mouse_set_left_down(0);
            building_construction_cancel();
            building_construction_clear_type();
            window_city_show();
            buffer_reset(&counters);
            map_routing_load_state(&counters);
            take_sample(&after);
            plays++;
            if (!is_same_sample(&before, &after)) {
                for (int piece = 0; piece < after.num_pieces; piece++) {
                    if (after.piece[piece] != before.piece[piece]) {
                        printf("  changed the piece created at file_io.c line %d\n", after.line[piece]);
                    }
                }
                printf("PLAY type %d try %d:%s the city changed without a command%s\n", type, n, played.log,
                    before.routes != after.routes ? " (routes differ)" : "");
                failed++;
            }
            for (int c = 0; c < played.count; c++) {
                commands++;
                applied += game_command_execute(&played.command[c]) != 0;
            }
            for (int tick = 0; tick < TICKS_BETWEEN_PLAYS; tick++) {
                run_tick();
            }
        }
        game_command_set_handler(0);
        building_construction_set_shared(0);
        fflush(stdout);
    }
    printf("headless: %d plays with %d tools issued %d commands, %d applied, %d changed the city without one\n",
        plays, tools, commands, applied, failed);
    fflush(stdout);
    return failed;
}

int game_headless_preview_run(const headless_options *headless)
{
    options = headless;
    static sample samples[TICKS];
    int build_failures = check_build_commands();
    if (build_failures < 0) {
        return 2;
    }
    int roaming_failures = check_roaming_paths();
    if (roaming_failures < 0) {
        return 2;
    }
    build_failures += roaming_failures;
    int bridge_failures = check_bridge_count();
    if (bridge_failures < 0) {
        return 2;
    }
    build_failures += bridge_failures;
    int animal_failures = check_animals();
    if (animal_failures < 0) {
        return 2;
    }
    build_failures += animal_failures;
    int interface_failures = check_interface();
    if (interface_failures < 0) {
        return 2;
    }
    build_failures += interface_failures;
    int play_failures = check_random_play();
    if (play_failures < 0) {
        return 2;
    }
    build_failures += play_failures;
    int drag_failures = check_interrupted_drag();
    if (drag_failures < 0) {
        return 2;
    }
    build_failures += drag_failures;
    build_failures += check_own_settings();
    int scenarios = 0, failed = 0, unlifted_noticed = 0, preview_only = 0, untested_tools = 0;
    building_construction_set_shared(1);
    for (int i = 0; i < COUNT_OF(TOOLS); i++) {
        const tool *t = &TOOLS[i];
        int tested = 0;
        for (int n = 0; n < DRAGS_PER_TOOL; n++) {
            seed = options->clock_seed * 7919u + i * 101u + n;
            static test_case s;
            memset(&s, 0, sizeof(s));
            if (!load_city()) {
                return 2;
            }
            int builds = find_drag(t, -1, -1, &s.own);
            if (!builds) {
                // nothing can be built with this tool here, but it can still be previewed
                if (!load_city()) {
                    return 2;
                }
                int x, y;
                if (!pick_anchor(t->area, &x, &y)) {
                    continue;
                }
                random_drag(t, x, y, &s.own);
                preview_only++;
            }
            for (int p = 0; p < COUNT_OF(s.partner); p++) {
                if (!load_city()) {
                    return 2;
                }
                int partner = PARTNER_TOOLS[(i + n * 5 + p) % COUNT_OF(PARTNER_TOOLS)];
                if (find_drag(&TOOLS[partner], s.own.x0, s.own.y0, &s.partner[s.num_partner])) {
                    s.partner_tool[s.num_partner++] = partner;
                }
            }
            tested++;
            scenarios++;
            int line;
            if (!load_city()) {
                return 2;
            }
            play(t, &s, NOBODY_PREVIEWS, samples, &line);
            if (!load_city()) {
                return 2;
            }
            if (play(t, &s, PREVIEW_LIFTED, samples, &line) >= 0) {
                printf("PREVIEW %s %d (%d,%d)-(%d,%d): differs with the preview lifted\n",
                    t->name, n, s.own.x0, s.own.y0, s.own.x1, s.own.y1);
                failed++;
            }
            if (!load_city()) {
                return 2;
            }
            printf("  without lifting:\n");
            if (play(t, &s, PREVIEW_LEFT_ON_MAP, samples, &line) >= 0) {
                unlifted_noticed++;
            }
            fflush(stdout);
        }
        printf("PREVIEW %s: %d drags played\n", t->name, tested);
        if (!tested) {
            untested_tools++;
        }
    }
    building_construction_set_shared(0);
    printf("headless: %d drags, %d differ with the preview lifted, %d differ without lifting, "
        "%d of the drags could not build anything, %d tools not tested\n",
        scenarios, failed, unlifted_noticed, preview_only, untested_tools);
    fflush(stdout);
    if (failed || build_failures) {
        return 1;
    }
    return scenarios ? 0 : 2;
}
