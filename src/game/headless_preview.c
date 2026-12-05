#include "headless_preview.h"

#include "building/building.h"
#include "building/construction.h"
#include "building/count.h"
#include "building/destruction.h"
#include "building/menu.h"
#include "building/monument.h"
#include "building/properties.h"
#include "building/rotation.h"
#include "building/storage.h"
#include "building/type.h"
#include "city/buildings.h"
#include "city/finance.h"
#include "city/message.h"
#include "city/population.h"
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
#include "game/orientation.h"
#include "game/settings.h"
#include "game/shared_undo.h"
#include "game/tick.h"
#include "game/undo.h"
#include "game/time.h"
#include "graphics/screen.h"
#include "graphics/window.h"
#include "input/hotkey.h"
#include "input/mouse.h"
#include "map/building.h"
#include "map/bridge.h"
#include "map/building_tiles.h"
#include "map/grid.h"
#include "map/image.h"
#include "map/property.h"
#include "map/routing.h"
#include "map/routing_data.h"
#include "map/routing_terrain.h"
#include "map/sprite.h"
#include "map/terrain.h"
#include "map/tile_values.h"
#include "map/tiles.h"
#include "map/water_supply.h"
#include "window/city.h"
#include "window/message_list.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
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
#define BURN_OUT_TICKS 3000
#define DUST_TICKS 100
// Storages whose positions are this far apart cannot touch
#define STORAGE_REACH 6
#define CLEAR_TOOL 6
#define REPAIR_TOOL 8
#define FAR_BUILD_TRIES 6
#define FAR_AWAY 20
#define UNDO_EXPIRED_TICKS 600
#define TICK_BEFORE_COLLAPSES 43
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

// As start_drag(), with the building turned the given way. Returns whether the drag is on
static int start_turned_drag(building_type type, const drag *d, const building_rotation_settings *rotation)
{
    building_construction_set_type(type, 0);
    building_rotation_set_settings(rotation);
    if (type == BUILDING_HIPPODROME) {
        // what drawing the cursor does
        building_rotation_force_two_orientations();
    }
    aim_bridge(type, d);
    building_construction_start(d->x0, d->y0, map_grid_offset(d->x0, d->y0));
    int on = building_construction_in_progress();
    if (on) {
        building_construction_update(d->x1, d->y1, map_grid_offset(d->x1, d->y1));
    }
    return on;
}

// Builds in one go, as applying a build command would
static void build(building_type type, const drag *d)
{
    // a command has to bring its own rotation, whatever this player last turned theirs to: also the road
    // direction, which choosing the next garden or temple after a build turns, and a gatehouse takes
    building_rotation_settings own = { 0, 0, 1 };
    building_rotation_set_settings(&own);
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
    int ok = start_turned_drag(t->type, d, rotation);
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
    if (way == AS_A_COMMAND) {
        // which for a lone player would also forget what there is to undo
        building_construction_set_shared(0);
    }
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

// The question a tool's drag is answered yes to, if it asks one
static building_construction_question question_of(const tool *t)
{
    if (t->area == ON_BRIDGE) {
        return BUILDING_CONSTRUCTION_ASK_DELETE_BRIDGE;
    }
    return t->area == ON_RUBBLE ? BUILDING_CONSTRUCTION_ASK_REPAIR : BUILDING_CONSTRUCTION_ASK_NOTHING;
}

// Applies the command that the given player's drag would send. Returns whether it changed the map
static int build_as(int player, const tool *t, const drag *d, const building_rotation_settings *rotation)
{
    int built = 0;
    building_construction_order order;
    // A command takes only what the city's menu has, which the lone builds here never ask.
    // Allow everything, so that both build the same
    building_menu_enable_all();
    if (start_turned_drag(t->type, d, rotation) && building_construction_release(&order)) {
        order.confirmed = question_of(t);
        issued.count = 0;
        game_command_set_handler(keep_command);
        game_command_issue_build(&order);
        game_command_set_handler(0);
        if (issued.count == 1) {
            game_command command = issued.command;
            command.from_guest = player;
            uint64_t before = hash_map();
            game_command_execute(&command);
            built = hash_map() != before;
        }
    }
    building_construction_cancel();
    building_construction_clear_type();
    building_rotation_reset_rotation();
    window_city_show();
    return built;
}

static int undo_as(int player)
{
    game_command command = { GAME_COMMAND_UNDO };
    command.from_guest = player;
    return game_command_execute(&command);
}

// What stands on each tile
typedef struct {
    int terrain[GRID_SIZE * GRID_SIZE];
    int plaza[GRID_SIZE * GRID_SIZE];
    int building[GRID_SIZE * GRID_SIZE]; // its type, which unlike its number does not depend on what else was built
    int state[GRID_SIZE * GRID_SIZE];
    int treasury;
} ground;

static void take_ground(ground *g)
{
    for (int i = 0; i < GRID_SIZE * GRID_SIZE; i++) {
        g->terrain[i] = map_terrain_get(i) & ~(TERRAIN_RESERVOIR_RANGE | TERRAIN_FOUNTAIN_RANGE);
        g->plaza[i] = map_property_is_plaza_earthquake_or_overgrown_garden(i) != 0;
        g->building[i] = map_building_at(i) ? building_get(map_building_at(i))->type : 0;
        int state = map_building_at(i) ? building_get(map_building_at(i))->state : 0;
        // which the next change to any building turns into the other
        g->state[i] = state == BUILDING_STATE_CREATED ? BUILDING_STATE_IN_USE : state;
    }
    g->treasury = city_finance_treasury();
}

// What undo leaves behind of a build, even for a lone player: such as the road a gatehouse laid
typedef struct {
    int added[GRID_SIZE * GRID_SIZE];
    int removed[GRID_SIZE * GRID_SIZE];
    int tiles;
    int money;
} leftovers;

static void expect_leftovers(ground *expected, const leftovers *l)
{
    for (int i = 0; i < GRID_SIZE * GRID_SIZE; i++) {
        expected->terrain[i] = (expected->terrain[i] | l->added[i]) & ~l->removed[i];
    }
    expected->treasury += l->money;
}

/**
 * Pictures are not compared: they depend on the order things were drawn in, and a lone player's undo
 * does not bring all of them back either. check_undo_alone() holds a shared undo to exactly what a
 * lone one does, pictures and all.
 */
static int is_expected_ground(const ground *expected)
{
    static ground now;
    take_ground(&now);
    int differing = 0;
    for (int i = 0; i < GRID_SIZE * GRID_SIZE; i++) {
        if (now.terrain[i] != expected->terrain[i] || now.plaza[i] != expected->plaza[i] ||
            now.building[i] != expected->building[i] || now.state[i] != expected->state[i]) {
            if (differing++ < 4) {
                printf("  tile (%d,%d): terrain %x for %x, building %d for %d, state %d for %d\n",
                    map_grid_offset_to_x(i), map_grid_offset_to_y(i), now.terrain[i], expected->terrain[i],
                    now.building[i], expected->building[i], now.state[i], expected->state[i]);
            }
        }
    }
    if (now.treasury != expected->treasury) {
        printf("  money: %d for %d\n", now.treasury, expected->treasury);
        differing++;
    }
    return !differing;
}

typedef struct {
    const tool *tool;
    drag drag;
    building_rotation_settings rotation;
} undo_case;

static int load_shared_city(building_type type)
{
    building_construction_set_shared(0);
    if (!load_city_for(type)) {
        return 0;
    }
    building_construction_set_shared(1);
    return 1;
}

static int undo_failure(const undo_case *c, const char *what)
{
    printf("UNDO %s (%d,%d)-(%d,%d) rotation %d %d %d: %s\n", c->tool->name, c->drag.x0, c->drag.y0,
        c->drag.x1, c->drag.y1, c->rotation.rotation, c->rotation.variant, c->rotation.road_orientation, what);
    return 1;
}

/**
 * One player builds and takes it back while the other holds a drag: the city has to end up, and
 * carry on, exactly as when a lone player takes the same build back
 *
 * @return -1 if the run could not be done, 0 if the drag built nothing that a lone player can
 *         undo, otherwise 1, adding to the failures
 */
static int check_undo_alone(const undo_case *c, int n, int *failed)
{
    static sample lone, lone_later;
    building_construction_set_shared(0);
    if (!load_city_for(c->tool->type)) {
        return -1;
    }
    uint64_t before = hash_map();
    build_with(DIRECTLY, c->tool, &c->drag, &c->rotation, question_of(c->tool), 0, 0);
    if (hash_map() == before) {
        return 0;
    }
    int undoable = game_can_undo();
    if (undoable) {
        game_undo_perform();
        take_sample(&lone);
        for (int tick = 0; tick < AFTER_TICKS; tick++) {
            run_tick();
        }
        take_sample(&lone_later);
    }

    if (!load_shared_city(c->tool->type)) {
        return -1;
    }
    if (undo_as(0)) {
        *failed += undo_failure(c, "something to undo before anything was built");
    }
    if (!build_as(0, c->tool, &c->drag, &c->rotation)) {
        *failed += undo_failure(c, "the command built nothing");
        return 1;
    }
    if (game_can_undo() || game_shared_undo_is_available(1)) {
        *failed += undo_failure(c, "someone else can undo it");
    }
    if (game_shared_undo_is_available(0) != undoable) {
        *failed += undo_failure(c, undoable ? "cannot be undone" : "can be undone, unlike alone");
        return undoable;
    }
    if (!undoable) {
        return 0;
    }
    const tool *other = &TOOLS[PARTNER_TOOLS[n % COUNT_OF(PARTNER_TOOLS)]];
    drag other_drag;
    random_drag(other, c->drag.x0, c->drag.y0, &other_drag);
    start_drag(other->type, &other_drag);
    building_construction_lift_preview();
    int undone = undo_as(0);
    building_construction_redraw_preview();
    building_construction_cancel();
    building_construction_clear_type();
    if (!undone) {
        *failed += undo_failure(c, "refused");
        return 1;
    }
    if (!compare(c->tool->name, "after undo", &lone)) {
        *failed += undo_failure(c, "not what undoing alone does");
    }
    if (undo_as(0)) {
        *failed += undo_failure(c, "undone twice");
    }
    for (int tick = 0; tick < AFTER_TICKS; tick++) {
        run_tick();
    }
    if (!compare(c->tool->name, "later", &lone_later)) {
        *failed += undo_failure(c, "carries on unlike after undoing alone");
    }
    return 1;
}

/**
 * Notes what a lone player's undo of a build leaves behind
 *
 * @return -1 if the run could not be done, 0 if a lone player cannot undo this build, otherwise 1
 */
static int find_leftovers(building_type city_type, const undo_case *c, leftovers *l)
{
    static ground before, after;
    building_construction_set_shared(0);
    if (!load_city_for(city_type)) {
        return -1;
    }
    take_ground(&before);
    build_with(DIRECTLY, c->tool, &c->drag, &c->rotation, question_of(c->tool), 0, 0);
    if (!game_can_undo()) {
        return 0;
    }
    game_undo_perform();
    take_ground(&after);
    l->tiles = 0;
    l->money = after.treasury - before.treasury;
    for (int i = 0; i < GRID_SIZE * GRID_SIZE; i++) {
        l->added[i] = after.terrain[i] & ~before.terrain[i];
        l->removed[i] = before.terrain[i] & ~after.terrain[i];
        l->tiles += l->added[i] || l->removed[i];
    }
    return 1;
}

// Looks for something for the other player to build well away from the first build
static int find_far_build(const undo_case *c, undo_case *far)
{
    for (int i = 0; i < FAR_BUILD_TRIES; i++) {
        far->tool = &TOOLS[PARTNER_TOOLS[pick(COUNT_OF(PARTNER_TOOLS))]];
        far->rotation = c->rotation;
        if (!load_city_for(c->tool->type)) {
            return -1;
        }
        if (find_drag(far->tool, -1, -1, &far->drag) &&
            (abs(far->drag.x0 - c->drag.x0) > FAR_AWAY || abs(far->drag.y0 - c->drag.y0) > FAR_AWAY)) {
            return 1;
        }
    }
    return 0;
}

// Each takes back their own build, leaving the other's
static int check_undo_apart(const undo_case *c, int *failed)
{
    static leftovers mine, theirs;
    static ground only_far, untouched;
    undo_case far;
    building_construction_set_shared(0);
    int found = find_far_build(c, &far);
    if (found <= 0) {
        return found;
    }
    found = find_leftovers(c->tool->type, c, &mine);
    if (found > 0) {
        found = find_leftovers(c->tool->type, &far, &theirs);
    }
    if (found <= 0) {
        return found;
    }
    if (!load_shared_city(c->tool->type)) {
        return -1;
    }
    if (!build_as(1, far.tool, &far.drag, &far.rotation) || !game_shared_undo_is_available(1)) {
        return 0;
    }
    take_ground(&only_far);

    if (!load_shared_city(c->tool->type)) {
        return -1;
    }
    take_ground(&untouched);
    if (!build_as(0, c->tool, &c->drag, &c->rotation) || !build_as(1, far.tool, &far.drag, &far.rotation) ||
        !game_shared_undo_is_available(1)) {
        return 0;
    }
    if (!undo_as(0)) {
        *failed += undo_failure(c, "refused because the other built elsewhere");
        return 1;
    }
    expect_leftovers(&only_far, &mine);
    if (!is_expected_ground(&only_far)) {
        *failed += undo_failure(c, "undoing it did not leave just the other's build");
        undo_failure(&far, "was the other's build");
    }
    expect_leftovers(&untouched, &mine);
    expect_leftovers(&untouched, &theirs);
    if (!undo_as(1) || !is_expected_ground(&untouched)) {
        *failed += undo_failure(c, "undoing both did not bring the city back");
        undo_failure(&far, "was the other's build");
    }
    return 1;
}

// The other player clears what was built: undo must not touch that, until the clearing is undone
static int check_undo_touched(const undo_case *c, int *failed)
{
    static sample cleared, current;
    static leftovers mine;
    static ground untouched;
    undo_case clearing = *c;
    clearing.tool = &TOOLS[CLEAR_TOOL];
    int found = find_leftovers(c->tool->type, c, &mine);
    if (found <= 0) {
        return found;
    }
    for (int clearer_goes_first = 0; clearer_goes_first < 2; clearer_goes_first++) {
        if (!load_shared_city(c->tool->type)) {
            return -1;
        }
        take_ground(&untouched);
        if (!build_as(0, c->tool, &c->drag, &c->rotation) ||
            !build_as(1, clearing.tool, &clearing.drag, &clearing.rotation) || !game_shared_undo_is_available(1)) {
            return 0;
        }
        if (clearer_goes_first) {
            expect_leftovers(&untouched, &mine);
            if (!undo_as(1) || !undo_as(0) || !is_expected_ground(&untouched)) {
                *failed += undo_failure(c, "undoing the clearing and then this did not bring the city back");
            }
        } else {
            take_sample(&cleared);
            int undone = undo_as(0);
            take_sample(&current);
            if (undone || !is_same_sample(&current, &cleared)) {
                *failed += undo_failure(c, "undone although the other player had cleared there");
            }
            if (!undo_as(1)) {
                *failed += undo_failure(c, "the other player could no longer undo their clearing");
            }
        }
    }
    return 1;
}

// Whether a lone player could still undo the same road after the same short wait: a busy city can end it sooner
static int lone_road_outlasts_a_short_wait(const drag *d)
{
    building_construction_set_shared(0);
    if (!load_city_for(BUILDING_ROAD)) {
        return -1;
    }
    build(BUILDING_ROAD, d);
    for (int tick = 0; tick < AFTER_TICKS; tick++) {
        run_tick();
    }
    return game_can_undo();
}

// What ends the chance to undo
static int check_undo_ends(void)
{
    static const char *WAYS[] = { "waiting a short while", "waiting long", "turning the map", "a new year",
        "playing alone again", "loading a game" };
    int failed = 0;
    for (int way = 0; way < COUNT_OF(WAYS); way++) {
        if (!load_shared_city(BUILDING_ROAD)) {
            return -1;
        }
        const tool *road = &TOOLS[0];
        drag d;
        building_rotation_settings rotation = { 0, 0, 1 };
        int built = 0;
        seed = options->clock_seed * 3571u;
        for (int i = 0; i < MAX_CANDIDATES && !built; i++) {
            int x, y;
            if (!pick_anchor(ON_OPEN_LAND, &x, &y)) {
                break;
            }
            random_drag(road, x, y, &d);
            built = build_as(0, road, &d, &rotation);
        }
        if (!built) {
            printf("UNDO: nowhere to build a road, so nothing ends the chance to undo\n");
            break;
        }
        int turned_own_view = 0;
        if (way <= 1) {
            for (int tick = 0; tick < (way ? UNDO_EXPIRED_TICKS : AFTER_TICKS); tick++) {
                run_tick();
            }
        } else if (way == 2) {
            // a player who turns only their own view keeps the chance to undo
            turned_own_view = city_view_is_own();
            if (turned_own_view) {
                game_orientation_rotate_left();
            } else {
                game_command turn = { GAME_COMMAND_SET_MAP_ORIENTATION, { (city_view_orientation() + 2) % 8 } };
                game_command_execute(&turn);
            }
        } else if (way == 3) {
            game_tick_cheat_year();
        } else if (way == 4) {
            building_construction_set_shared(0);
            building_construction_set_shared(1);
        } else if (game_file_load_saved_game(options->save_file) != FILE_LOAD_SUCCESS) {
            return -1;
        }
        int available = game_shared_undo_is_available(0);
        int expected = way == 2 && turned_own_view ? 1 : way ? 0 : lone_road_outlasts_a_short_wait(&d);
        if (expected < 0) {
            return -1;
        }
        if (available != expected) {
            printf("UNDO after %s: %s\n", WAYS[way], available ? "still possible" : "no longer possible");
            failed++;
        }
    }
    return failed;
}

// Warehouses and granaries each need settings of their own, and rubble a building that is still there
static int count_loose_ends(int *storages, int *rubble)
{
    *storages = 0;
    *rubble = 0;
    for (int i = 1; i < building_count(); i++) {
        const building *b = building_get(i);
        if (b->state != BUILDING_STATE_IN_USE && b->state != BUILDING_STATE_CREATED) {
            continue;
        }
        if (b->type != BUILDING_WAREHOUSE && b->type != BUILDING_GRANARY) {
            continue;
        }
        const data_storage *s = b->storage_id ? building_storage_get_array_entry(b->storage_id) : 0;
        if (!s || !s->in_use || s->building_id != b->id) {
            (*storages)++;
        }
    }
    for (int i = 0; i < GRID_SIZE * GRID_SIZE; i++) {
        unsigned int id = map_building_rubble_building_id(i);
        if (id && building_get(id)->state == BUILDING_STATE_UNUSED) {
            (*rubble)++;
        }
    }
    return *storages + *rubble;
}

// Whether the city, playing alone or sharing it, still lets the first player undo
static int can_undo_now(int shared)
{
    return shared ? game_shared_undo_is_available(0) : game_can_undo();
}

// Has some building well away from the given tile fall down at the next check. Returns its number
static unsigned int wear_out_a_building(int x, int y)
{
    for (int i = 1; i < building_count(); i++) {
        building *b = building_get(i);
        if (b->state == BUILDING_STATE_IN_USE && !b->fire_proof && !b->house_size && !b->prev_part_building_id &&
            b->type != BUILDING_HIPPODROME && !building_properties_for_type(b->type)->shared &&
            (abs(b->x - x) > FAR_AWAY || abs(b->y - y) > FAR_AWAY)) {
            b->damage_risk = 250;
            return b->id;
        }
    }
    return 0;
}

// The chance to undo has to end when it would for a lone player, whatever the city does to end it
static int check_undo_lasts(void)
{
    static const int LASTING_TOOLS[] = { 0, 5, 6, 10, 23, 24 };
    int runs = 0, cut_short = 0, fallen = 0, failed = 0;
    for (int i = 0; i < COUNT_OF(LASTING_TOOLS); i++) {
        for (int collapse = 0; collapse < 2; collapse++) {
            const tool *t = &TOOLS[LASTING_TOOLS[i]];
            building_rotation_settings rotation = { 0, 0, 1 };
            undo_case c = { t };
            c.rotation = rotation;
            building_construction_set_shared(0);
            if (!load_city_for(t->type)) {
                return -1;
            }
            seed = options->clock_seed * 4099u + i;
            if (!find_drag(t, -1, -1, &c.drag)) {
                continue;
            }
            int lasted[2] = { -1, -1 };
            for (int shared = 0; shared < 2; shared++) {
                building_construction_set_shared(0);
                if (!load_city_for(t->type)) {
                    return -1;
                }
                // buildings fall at one point of the day, which has to come before undo ends anyway
                while (collapse && game_time_tick() != TICK_BEFORE_COLLAPSES) {
                    run_tick();
                }
                if (shared) {
                    building_construction_set_shared(1);
                    build_as(0, t, &c.drag, &c.rotation);
                } else {
                    build_with(DIRECTLY, t, &c.drag, &c.rotation, question_of(t), 0, 0);
                }
                if (!can_undo_now(shared)) {
                    break;
                }
                unsigned int worn = collapse ? wear_out_a_building(c.drag.x0, c.drag.y0) : 0;
                lasted[shared] = 0;
                while (lasted[shared] < UNDO_EXPIRED_TICKS && can_undo_now(shared)) {
                    run_tick();
                    lasted[shared]++;
                }
                fallen += !shared && worn && building_get(worn)->state != BUILDING_STATE_IN_USE;
            }
            if (lasted[0] < 0) {
                continue;
            }
            runs++;
            cut_short += lasted[0] < 500;
            if (lasted[0] != lasted[1]) {
                printf("UNDO %s%s: lasts %d ticks, but %d for a lone player\n", t->name,
                    collapse ? " with a building about to fall" : "", lasted[1], lasted[0]);
                failed++;
            }
        }
    }
    printf("headless: undo lasted compared %d times, %d of them cut short, %d with a building falling, "
        "%d failures\n", runs, cut_short, fallen, failed);
    return failed;
}

// Things built over what already stands there
typedef struct {
    tool base;
    tool top;
} covering;

static const covering COVERINGS[] = {
    { { "wall", BUILDING_WALL, 5, NEAR_BUILDINGS }, { "gatehouse on a wall", BUILDING_GATEHOUSE, 0, NEAR_BUILDINGS } },
    { { "road", BUILDING_ROAD, 5, NEAR_BUILDINGS }, { "gatehouse on a road", BUILDING_GATEHOUSE, 0, NEAR_BUILDINGS } },
    { { "wall", BUILDING_WALL, 5, NEAR_BUILDINGS }, { "tower on a wall", BUILDING_TOWER, 0, NEAR_BUILDINGS } },
    { { "road", BUILDING_ROAD, 5, NEAR_BUILDINGS }, { "warehouse on a road", BUILDING_WAREHOUSE, 0, NEAR_BUILDINGS } },
    { { "road", BUILDING_ROAD, 5, NEAR_BUILDINGS }, { "granary on a road", BUILDING_GRANARY, 0, NEAR_BUILDINGS } },
    { { "aqueduct", BUILDING_AQUEDUCT, 5, NEAR_BUILDINGS },
        { "reservoir on an aqueduct", BUILDING_RESERVOIR, 0, NEAR_BUILDINGS } },
    { { "road", BUILDING_ROAD, 5, NEAR_BUILDINGS },
        { "triumphal arch on a road", BUILDING_TRIUMPHAL_ARCH, 0, NEAR_BUILDINGS } },
    { { "road", BUILDING_ROAD, 5, NEAR_BUILDINGS }, { "roadblock on a road", BUILDING_ROADBLOCK, 0, NEAR_BUILDINGS } },
    { { "highway", BUILDING_HIGHWAY, 5, NEAR_BUILDINGS },
        { "roadblock on a highway", BUILDING_ROADBLOCK, 0, NEAR_BUILDINGS } },
};

static int load_covering_city(void)
{
    building_construction_set_shared(0);
    if (!load_city()) {
        return 0;
    }
    config_set(CONFIG_GP_CH_WAREHOUSES_GRANARIES_OVER_ROAD_PLACEMENT, 1);
    city_buildings_earn_triumphal_arch();
    building_menu_update();
    return 1;
}

static int covers(const drag *base)
{
    static int before[16];
    int n = 0, changed = 0;
    for (int y = base->y0; y <= base->y1; y++) {
        for (int x = base->x0; x <= base->x1 && n < 16; x++) {
            int offset = map_grid_offset(x, y);
            unsigned int id = map_building_at(offset);
            int now = map_terrain_get(offset) * 1024 + (id ? building_get(id)->type : 0);
            changed += before[n] != now;
            before[n++] = now;
        }
    }
    return changed;
}

/**
 * Looks for a place where the base can be built and then covered, trying one site after another.
 * Returns -1 if the city cannot be loaded, 0 if there is no such place, otherwise 1
 */
static int find_covering(const covering *v, drag *base, drag *top)
{
    if (!load_covering_city()) {
        return -1;
    }
    for (int attempt = 0; attempt < 300; attempt++) {
        int x, y;
        if (!pick_anchor(ON_OPEN_LAND, &x, &y)) {
            return 0;
        }
        int upright = attempt & 1;
        *base = (drag) { x, y, x + (upright ? 0 : 5), y + (upright ? 5 : 0) };
        uint64_t before = hash_map();
        build(v->base.type, base);
        if (hash_map() == before) {
            continue;
        }
        for (int offset = 0; offset < 15; offset++) {
            int along = 1 + offset / 3, across = offset % 3 - 1;
            int tx = x + (upright ? across : along), ty = y + (upright ? along : across);
            *top = (drag) { tx, ty, tx, ty };
            covers(base);
            before = hash_map();
            build(v->top.type, top);
            if (hash_map() != before && covers(base)) {
                return 1;
            }
        }
    }
    return 0;
}

// Undo leaves behind the road that a gatehouse laid in front of itself and behind
static void allow_gate_roads(ground *expected, int x, int y)
{
    for (int along = 0; along < 2; along++) {
        int sides[] = { map_grid_offset(x + along, y - 1), map_grid_offset(x + along, y + 2),
            map_grid_offset(x - 1, y + along), map_grid_offset(x + 2, y + along) };
        for (int i = 0; i < COUNT_OF(sides); i++) {
            if (!map_building_at(sides[i])) {
                expected->terrain[sides[i]] |= map_terrain_get(sides[i]) & TERRAIN_ROAD;
            }
        }
    }
}

static int check_covering(const covering *v)
{
    static ground under;
    building_rotation_settings rotation = { 0, 0, 1 };
    drag base, top;
    seed = options->clock_seed * 5003u + v->top.type;
    int found = find_covering(v, &base, &top);
    if (found <= 0) {
        if (!found) {
            printf("UNDO %s: no place to try it\n", v->top.name);
        }
        return found;
    }
    int failed = 0;
    for (int shared = 0; shared < 2; shared++) {
        const char *who = shared ? "sharing" : "alone";
        if (!load_covering_city()) {
            return -1;
        }
        if (shared) {
            building_construction_set_shared(1);
            build_as(1, &v->base, &base, &rotation);
        } else {
            build_with(DIRECTLY, &v->base, &base, &rotation, BUILDING_CONSTRUCTION_ASK_NOTHING, 0, 0);
        }
        take_ground(&under);
        uint64_t before = hash_map();
        if (shared) {
            build_as(0, &v->top, &top, &rotation);
        } else {
            build_with(DIRECTLY, &v->top, &top, &rotation, BUILDING_CONSTRUCTION_ASK_NOTHING, 0, 0);
        }
        if (hash_map() == before || !can_undo_now(shared)) {
            printf("UNDO %s %s: built %d, cannot be tried\n", v->top.name, who, hash_map() != before);
            continue;
        }
        // undoing a warehouse leaves a road where its tower stood
        int tower = 0;
        for (int id = 1; id < building_count(); id++) {
            if (building_get(id)->type == BUILDING_WAREHOUSE && v->top.type == BUILDING_WAREHOUSE) {
                tower = building_get(id)->grid_offset;
            }
        }
        int undone = 1;
        if (shared) {
            undone = undo_as(0);
        } else {
            game_undo_perform();
        }
        if (tower) {
            under.terrain[tower] |= map_terrain_get(tower) & TERRAIN_ROAD;
        }
        if (v->top.type == BUILDING_GATEHOUSE) {
            allow_gate_roads(&under, top.x0, top.y0);
        }
        if (!undone || !is_expected_ground(&under)) {
            printf("UNDO %s %s: %s\n", v->top.name, who,
                undone ? "does not give back what was covered" : "refused");
            failed++;
        }
    }
    return failed;
}

// Has the player build on open land, trying one place after another. A building to keep clear of
// can be given by where it stood: no storage is wide enough to reach it from further off
static int build_somewhere(int player, const tool *t, const building_rotation_settings *rotation,
    const drag *keep_clear_of)
{
    for (int attempt = 0; attempt < 200; attempt++) {
        int x, y;
        if (!pick_anchor(ON_OPEN_LAND, &x, &y)) {
            break;
        }
        if (keep_clear_of && abs(x - keep_clear_of->x0) < STORAGE_REACH && abs(y - keep_clear_of->y0) < STORAGE_REACH) {
            continue;
        }
        drag d = { x, y, x, y };
        if (build_as(player, t, &d, rotation)) {
            return 1;
        }
    }
    return 0;
}

// One player demolishes storage, the other builds some, and the first takes the demolishing back
static int check_undo_storage(void)
{
    static const tool STORES[] = {
        { "granary", BUILDING_GRANARY, 0, NEAR_BUILDINGS },
        { "warehouse", BUILDING_WAREHOUSE, 0, NEAR_BUILDINGS },
    };
    int runs = 0, failed = 0;
    for (int i = 0; i < COUNT_OF(STORES) * COUNT_OF(STORES); i++) {
        const tool *demolished = &STORES[i % COUNT_OF(STORES)];
        const tool *built = &STORES[i / COUNT_OF(STORES)];
        building_rotation_settings rotation = { 0, 0, 1 };
        if (!load_shared_city(BUILDING_ROAD)) {
            return -1;
        }
        seed = options->clock_seed * 6007u + i;
        if (!build_somewhere(1, demolished, &rotation, 0)) {
            printf("UNDO storage: nowhere to build a %s to demolish\n", demolished->name);
            continue;
        }
        // the next command ends the chance to undo that this one left
        game_shared_undo_clear();
        building *b = building_first_of_type(demolished->type);
        while (b->next_of_type) {
            b = b->next_of_type;
        }
        run_tick();
        unsigned int id = b->id;
        int storage_id = b->storage_id;
        building_storage_toggle_empty_all(storage_id);
        building_storage settings = *building_storage_get(storage_id);
        drag where = { b->x, b->y, b->x, b->y };
        if (!build_as(0, &TOOLS[CLEAR_TOOL], &where, &rotation) || !game_shared_undo_is_available(0)) {
            printf("UNDO storage: demolishing a %s cannot be undone\n", demolished->name);
            continue;
        }
        // on the cleared ground the other's building would rightly end the chance to undo
        if (!build_somewhere(1, built, &rotation, &where)) {
            printf("UNDO storage: nowhere to build a %s\n", built->name);
            continue;
        }
        runs++;
        int storages, rubble;
        int undone = undo_as(0);
        b = building_get(id);
        if (!undone) {
            printf("UNDO storage: demolishing a %s refused after the other built a %s\n", demolished->name,
                built->name);
            failed++;
        } else if (b->state == BUILDING_STATE_UNUSED || b->type != demolished->type || b->storage_id != storage_id ||
            memcmp(&settings, building_storage_get(storage_id), sizeof(building_storage))) {
            printf("UNDO storage: the %s did not come back with its settings after the other built a %s\n",
                demolished->name, built->name);
            failed++;
        }
        count_loose_ends(&storages, &rubble);
        if (storages) {
            printf("UNDO storage: %d storages are mixed up after bringing back a %s\n", storages, demolished->name);
            failed++;
        }
        if (!undo_as(1)) {
            printf("UNDO storage: the other could no longer undo their %s\n", built->name);
            failed++;
        }
        count_loose_ends(&storages, &rubble);
        if (storages) {
            printf("UNDO storage: %d storages are mixed up after undoing both\n", storages);
            failed++;
        }
    }
    printf("headless: undo of demolished storage tried %d times, %d failures\n", runs, failed);
    return failed;
}

// Lets a building that was set on fire burn out. Returns whether it did
static int burn_out(unsigned int id)
{
    for (int tick = 0; tick < BURN_OUT_TICKS; tick++) {
        run_tick();
        if (building_get(id)->state == BUILDING_STATE_RUBBLE && !building_is_still_burning(building_get(id))) {
            return 1;
        }
    }
    return 0;
}

// A house of more than one tile that stands in the city, or 0
static unsigned int find_large_house(void)
{
    for (int i = 1; i < building_count(); i++) {
        const building *b = building_get(i);
        if (b->state == BUILDING_STATE_IN_USE && b->house_size > 1) {
            return b->id;
        }
    }
    return 0;
}

// Puts a building up somewhere. Returns its number, or 0 if there is no room for it
static unsigned int put_up(const tool *t)
{
    for (int attempt = 0; attempt < 200; attempt++) {
        int x, y;
        if (!pick_anchor(ON_OPEN_LAND, &x, &y)) {
            break;
        }
        drag d = { x, y, x, y };
        uint64_t before = hash_map();
        build(t->type, &d);
        if (hash_map() != before) {
            building *b = building_first_of_type(t->type);
            while (b->next_of_type) {
                b = b->next_of_type;
            }
            return b->id;
        }
    }
    return 0;
}

/**
 * Puts a building up, or picks a large house, and brings it down, by collapse or by fire, leaving
 * rubble that names it
 *
 * @return its number and where it stood, or 0 if that cannot be done
 */
static unsigned int build_a_ruin(const tool *t, drag *area, int by_fire)
{
    unsigned int id = building_is_house(t->type) ? find_large_house() : put_up(t);
    if (!id) {
        return 0;
    }
    run_tick();
    *area = (drag) { GRID_SIZE, GRID_SIZE, 0, 0 };
    for (int i = 0; i < GRID_SIZE * GRID_SIZE; i++) {
        unsigned int at = map_building_at(i);
        if (at && building_main(building_get(at))->id == id) {
            int x = map_grid_offset_to_x(i);
            int y = map_grid_offset_to_y(i);
            area->x0 = x < area->x0 ? x : area->x0;
            area->y0 = y < area->y0 ? y : area->y0;
            area->x1 = x > area->x1 ? x : area->x1;
            area->y1 = y > area->y1 ? y : area->y1;
        }
    }
    building *b = building_get(id);
    if (by_fire) {
        building_destroy_by_fire(b);
        if (!burn_out(id)) {
            return 0;
        }
    } else {
        building_destroy_by_collapse(b);
        // nothing can be repaired while the dust is still in the air
        for (int tick = 0; tick < DUST_TICKS; tick++) {
            run_tick();
        }
    }
    // as the next tick would
    building_update_state();
    map_routing_update_land();
    b = building_get(id);
    return b->state == BUILDING_STATE_RUBBLE && map_building_rubble_building_id(b->grid_offset) == id ? id : 0;
}

// Rubble is cleared and brought back, and later cleared again once other things have been built
static int check_undo_rubble(void)
{
    static const tool LOT = { "house", BUILDING_HOUSE_VACANT_LOT, 0, NEAR_BUILDINGS };
    static const tool RUINED[] = {
        { "prefecture", BUILDING_PREFECTURE, 0, NEAR_BUILDINGS },
        { "temple", BUILDING_SMALL_TEMPLE_CERES, 0, NEAR_BUILDINGS },
        { "granary", BUILDING_GRANARY, 0, NEAR_BUILDINGS },
        { "warehouse", BUILDING_WAREHOUSE, 0, NEAR_BUILDINGS },
    };
    int runs = 0, reused = 0, failed = 0;
    for (int shared = 0; shared < 2; shared++) {
        const char *who = shared ? "sharing" : "alone";
        for (int i = 0; i < COUNT_OF(RUINED); i++) {
            building_rotation_settings rotation = { 0, 0, 1 };
            building_construction_set_shared(0);
            if (!load_city()) {
                return -1;
            }
            seed = options->clock_seed * 7001u + i;
            drag area;
            unsigned int id = build_a_ruin(&RUINED[i], &area, 0);
            if (!id) {
                printf("UNDO rubble %s: no ruined %s to try it on\n", who, RUINED[i].name);
                continue;
            }
            int storages, rubble_before, rubble;
            count_loose_ends(&storages, &rubble_before);
            building_construction_set_shared(shared);
            const tool *clear = &TOOLS[CLEAR_TOOL];
            if (shared) {
                build_as(0, clear, &area, &rotation);
            } else {
                build_with(DIRECTLY, clear, &area, &rotation, BUILDING_CONSTRUCTION_ASK_NOTHING, 0, 0);
            }
            if (!can_undo_now(shared)) {
                printf("UNDO rubble %s: clearing a ruined %s cannot be undone\n", who, RUINED[i].name);
                continue;
            }
            if (shared) {
                if (!undo_as(0)) {
                    printf("UNDO rubble %s: undo of a cleared %s was refused\n", who, RUINED[i].name);
                    failed++;
                }
            } else {
                game_undo_perform();
            }
            runs++;
            count_loose_ends(&storages, &rubble);
            if (rubble > rubble_before) {
                printf("UNDO rubble %s: %d tiles of a ruined %s name a building that is gone\n", who,
                    rubble - rubble_before, RUINED[i].name);
                failed++;
            }
            // build until something takes the number the ruined building had
            for (int attempt = 0; attempt < 3000 && building_get(id)->state == BUILDING_STATE_UNUSED; attempt++) {
                int x, y;
                if (!pick_anchor(ON_OPEN_LAND, &x, &y)) {
                    break;
                }
                drag d = { x, y, x, y };
                if (shared) {
                    build_as(1, &LOT, &d, &rotation);
                } else {
                    build_with(DIRECTLY, &LOT, &d, &rotation, BUILDING_CONSTRUCTION_ASK_NOTHING, 0, 0);
                }
            }
            if (building_get(id)->state == BUILDING_STATE_UNUSED ||
                building_get(id)->type != BUILDING_HOUSE_VACANT_LOT) {
                printf("UNDO rubble %s: nothing took the number of the %s\n", who, RUINED[i].name);
                failed++;
                continue;
            }
            reused++;
            int where = building_get(id)->grid_offset;
            if (shared) {
                build_as(0, clear, &area, &rotation);
            } else {
                build_with(DIRECTLY, clear, &area, &rotation, BUILDING_CONSTRUCTION_ASK_NOTHING, 0, 0);
            }
            if (building_get(id)->type != BUILDING_HOUSE_VACANT_LOT || map_building_at(where) != id) {
                printf("UNDO rubble %s: clearing the rubble again destroyed a house at (%d,%d)\n", who,
                    map_grid_offset_to_x(where), map_grid_offset_to_y(where));
                failed++;
            }
        }
    }
    building_construction_set_shared(0);
    printf("headless: undo of cleared rubble tried %d times, %d with its number reused, %d failures\n",
        runs, reused, failed);
    return failed;
}

// How many tiles of rubble name the given building
static int tiles_of_rubble(unsigned int id)
{
    int tiles = 0;
    for (int i = 0; i < GRID_SIZE * GRID_SIZE; i++) {
        tiles += map_building_rubble_building_id(i) == id;
    }
    return tiles;
}

typedef enum {
    LEAVES_IT, // nothing, so the first player's undo has to bring the rubble back
    CLEARS_THE_REST, // so does this
    REPAIRS_AND_DEMOLISHES // after this the undo has to be refused, if the tile named what was repaired
} partner_with_ruin;

// How many tiles of rubble in the area name a building
static int named_rubble(const drag *area)
{
    int tiles = 0;
    for (int y = area->y0; y <= area->y1; y++) {
        for (int x = area->x0; x <= area->x1; x++) {
            tiles += map_building_rubble_building_id(map_grid_offset(x, y)) != 0;
        }
    }
    return tiles;
}

// How many tiles of rubble in the area name a building that is no ruin
static int misnamed_rubble(const drag *area)
{
    int tiles = 0;
    for (int y = area->y0; y <= area->y1; y++) {
        for (int x = area->x0; x <= area->x1; x++) {
            unsigned int id = map_building_rubble_building_id(map_grid_offset(x, y));
            const building *b = building_get(id);
            tiles += id && b->state != BUILDING_STATE_RUBBLE &&
                (b->type != BUILDING_BURNING_RUIN || b->state != BUILDING_STATE_IN_USE);
        }
    }
    return tiles;
}

// The last tile of rubble in the area that names a building, away from where a warehouse keeps its tower
static int last_named_rubble(const drag *area)
{
    int tile = 0;
    for (int y = area->y0; y <= area->y1; y++) {
        for (int x = area->x0; x <= area->x1; x++) {
            if (map_building_rubble_building_id(map_grid_offset(x, y))) {
                tile = map_grid_offset(x, y);
            }
        }
    }
    return tile;
}

/**
 * One player clears one tile of a ruined building, then the other does something with what is left
 *
 * @return -1 if the run could not be done, 0 if it could not be tried, otherwise 1
 */
static int try_partial_clear(const tool *ruined, int by_fire, partner_with_ruin partner, int *failed)
{
    static const tool LOT = { "house", BUILDING_HOUSE_VACANT_LOT, 0, NEAR_BUILDINGS };
    static const char *PARTNER[] = { "left alone", "cleared by the other", "repaired and demolished by the other" };
    const char *how = by_fire ? "burnt" : "collapsed";
    building_rotation_settings rotation = { 0, 0, 1 };
    building_construction_set_shared(0);
    if (!load_city()) {
        return -1;
    }
    seed = options->clock_seed * 9001u + by_fire;
    drag area;
    unsigned int ruin = build_a_ruin(ruined, &area, by_fire);
    int tiles = ruin ? named_rubble(&area) : 0;
    if (tiles < 2) {
        printf("UNDO repair: no %s %s to try it on\n", how, ruined->name);
        return 0;
    }
    int tile = last_named_rubble(&area);
    // the ruin, or for a warehouse the one part of it that stood there
    unsigned int id = map_building_rubble_building_id(tile);
    int x = map_grid_offset_to_x(tile);
    int y = map_grid_offset_to_y(tile);
    drag one = { x, y, x, y };
    building_construction_set_shared(1);
    const tool *clear = &TOOLS[CLEAR_TOOL];
    if (!build_as(0, clear, &one, &rotation) || !game_shared_undo_is_available(0) ||
        named_rubble(&area) != tiles - 1) {
        printf("UNDO repair: one tile of a %s %s could not be cleared\n", how, ruined->name);
        return 0;
    }
    // clearing the last tile that names something does away with it, and with the name
    int gone = !tiles_of_rubble(id);
    map_tile_values cleared;
    map_tile_values_get(tile, 0, &cleared);
    if (partner == CLEARS_THE_REST && !build_as(1, clear, &area, &rotation)) {
        printf("UNDO repair: the rest of a %s %s could not be cleared\n", how, ruined->name);
        return 0;
    }
    if (partner == REPAIRS_AND_DEMOLISHES) {
        int repaired = build_as(1, &TOOLS[REPAIR_TOOL], &area, &rotation) && map_building_at(tile);
        if (repaired) {
            building_type type = building_main(building_get(map_building_at(tile)))->type;
            repaired = building_is_house(ruined->type) ? building_is_house(type) : type == ruined->type;
        }
        if (!repaired) {
            printf("UNDO repair: a %s %s could not be repaired\n", how, ruined->name);
            return 0;
        }
        if (!build_as(1, clear, &area, &rotation) || map_building_at(tile)) {
            printf("UNDO repair: a repaired %s could not be demolished\n", ruined->name);
            return 0;
        }
    }
    if (!game_shared_undo_is_available(0)) {
        printf("UNDO repair: undo of a %s %s was over before it was tried\n", how, ruined->name);
        return 0;
    }
    int has_to_be_refused = partner == REPAIRS_AND_DEMOLISHES && !gone;
    map_tile_values now;
    map_tile_values_get(tile, 0, &now);
    if (has_to_be_refused && !map_tile_values_hold_the_same(&cleared, &now)) {
        printf("UNDO repair: the ground of a %s %s changed, so a refusal shows nothing\n", how, ruined->name);
        (*failed)++;
    }
    int undone = undo_as(0);
    if (has_to_be_refused ? undone : partner != REPAIRS_AND_DEMOLISHES && !undone) {
        printf("UNDO repair: undo of a %s %s %s was %s\n", how, ruined->name, PARTNER[partner],
            undone ? "allowed" : "refused");
        (*failed)++;
    }
    if (undone && !map_terrain_is(tile, TERRAIN_RUBBLE)) {
        printf("UNDO repair: undo did not bring back the rubble of a %s %s\n", how, ruined->name);
        (*failed)++;
    }
    if (partner == LEAVES_IT && named_rubble(&area) != tiles - gone) {
        printf("UNDO repair: undo left the rubble of a %s %s with the wrong names\n", how, ruined->name);
        (*failed)++;
    }
    if (misnamed_rubble(&area)) {
        printf("UNDO repair: rubble of a %s %s %s names what is no ruin\n", how, ruined->name, PARTNER[partner]);
        (*failed)++;
    }
    if (partner != REPAIRS_AND_DEMOLISHES) {
        return 1;
    }
    // build until a house takes the number that the tile named, then clear the same tile again
    for (int attempt = 0; attempt < 3000; attempt++) {
        if (building_get(id)->state != BUILDING_STATE_UNUSED && building_is_house(building_get(id)->type)) {
            break;
        }
        if (attempt % 50 == 0) {
            run_tick();
        }
        int lot_x, lot_y;
        if (!pick_anchor(ON_OPEN_LAND, &lot_x, &lot_y)) {
            break;
        }
        if (lot_x == x && lot_y == y) {
            continue;
        }
        drag d = { lot_x, lot_y, lot_x, lot_y };
        build_as(1, &LOT, &d, &rotation);
    }
    if (building_get(id)->state == BUILDING_STATE_UNUSED || !building_is_house(building_get(id)->type)) {
        printf("UNDO repair: no house took the number after a %s %s\n", how, ruined->name);
        (*failed)++;
        return 1;
    }
    int where = building_get(id)->grid_offset;
    build_as(0, clear, &one, &rotation);
    if (map_building_at(where) != id || !building_is_house(building_get(id)->type)) {
        printf("UNDO repair: clearing where the %s %s stood destroyed a house at (%d,%d)\n", how, ruined->name,
            map_grid_offset_to_x(where), map_grid_offset_to_y(where));
        (*failed)++;
    }
    return 1;
}

// Whether repairing the area, as the given player when sharing, puts the building back on the tile
static int repairs(int shared, int player, drag *area, int tile, building_type type,
    const building_rotation_settings *rotation)
{
    const tool *repair = &TOOLS[REPAIR_TOOL];
    if (shared) {
        build_as(player, repair, area, rotation);
    } else {
        // yes to the question of whether to repair
        build_with(DIRECTLY, repair, area, rotation, BUILDING_CONSTRUCTION_ASK_REPAIR, 0, 0);
    }
    return map_building_at(tile) && building_main(building_get(map_building_at(tile)))->type == type;
}

// The game cannot repair a collapsed warehouse once a part of it is cleared, for a lone player either.
// Clearing a part does away with its record for good, so after an undo its rubble is back but unnamed,
// and the warehouse stays beyond repair.
static int try_cleared_warehouse(const tool *ruined, int shared, int *failed)
{
    const char *who = shared ? "sharing" : "alone";
    building_rotation_settings rotation = { 0, 0, 1 };
    building_construction_set_shared(0);
    if (!load_city()) {
        return -1;
    }
    seed = options->clock_seed * 9001u;
    drag area;
    if (!build_a_ruin(ruined, &area, 0)) {
        printf("UNDO repair %s: no collapsed %s to try it on\n", who, ruined->name);
        return 0;
    }
    int tiles = named_rubble(&area);
    int tile = last_named_rubble(&area);
    drag one = { map_grid_offset_to_x(tile), map_grid_offset_to_y(tile),
        map_grid_offset_to_x(tile), map_grid_offset_to_y(tile) };
    building_construction_set_shared(shared);
    // Untouched it can be repaired. Without seeing that, a repair that never happens would pass for a refusal
    if (!repairs(shared, 1, &area, tile, ruined->type, &rotation)) {
        printf("UNDO repair %s: an untouched collapsed %s could not be repaired\n", who, ruined->name);
        (*failed)++;
        return 1;
    }
    building_construction_set_shared(0);
    if (!load_city()) {
        return -1;
    }
    seed = options->clock_seed * 9001u;
    if (!build_a_ruin(ruined, &area, 0) || named_rubble(&area) != tiles || last_named_rubble(&area) != tile) {
        printf("UNDO repair %s: the same collapsed %s could not be set up twice\n", who, ruined->name);
        return 0;
    }
    building_construction_set_shared(shared);
    const tool *clear = &TOOLS[CLEAR_TOOL];
    if (shared) {
        build_as(0, clear, &one, &rotation);
    } else {
        build_with(DIRECTLY, clear, &one, &rotation, BUILDING_CONSTRUCTION_ASK_NOTHING, 0, 0);
    }
    if (!can_undo_now(shared) || named_rubble(&area) != tiles - 1) {
        printf("UNDO repair %s: one tile of a collapsed %s could not be cleared\n", who, ruined->name);
        return 0;
    }
    // A lone player gives up the undo by so much as trying to repair, so only the other of two tries first
    if (shared && repairs(shared, 1, &area, tile, ruined->type, &rotation)) {
        printf("UNDO repair %s: a collapsed %s with a part cleared was repaired after all\n", who, ruined->name);
        (*failed)++;
        return 1;
    }
    if (shared) {
        if (!undo_as(0)) {
            printf("UNDO repair %s: undo was refused after a failed repair of a %s\n", who, ruined->name);
            (*failed)++;
            return 1;
        }
    } else {
        game_undo_perform();
    }
    if (!map_terrain_is(tile, TERRAIN_RUBBLE) || named_rubble(&area) != tiles - 1 || misnamed_rubble(&area)) {
        printf("UNDO repair %s: undo did not bring back the rubble of a collapsed %s\n", who, ruined->name);
        (*failed)++;
    }
    if (repairs(shared, 1, &area, tile, ruined->type, &rotation)) {
        printf("UNDO repair %s: a collapsed %s was repaired without the record of a part\n", who, ruined->name);
        (*failed)++;
    }
    return 1;
}

// Rubble of which one player cleared a part must never come back once the other has done away with the ruin
static int check_undo_repair(void)
{
    static const tool RUINED[] = {
        { "temple", BUILDING_SMALL_TEMPLE_CERES, 0, NEAR_BUILDINGS },
        { "granary", BUILDING_GRANARY, 0, NEAR_BUILDINGS },
        { "warehouse", BUILDING_WAREHOUSE, 0, NEAR_BUILDINGS },
        { "large house", BUILDING_HOUSE_VACANT_LOT, 0, NEAR_BUILDINGS },
    };
    int runs = 0, wanted = 0, failed = 0;
    for (int i = 0; i < COUNT_OF(RUINED); i++) {
        if (building_is_house(RUINED[i].type)) {
            building_construction_set_shared(0);
            if (!load_city()) {
                return -1;
            }
            if (!find_large_house()) {
                printf("headless: no large house in this city to bring down\n");
                continue;
            }
        }
        // warehouses do not burn
        int ways = RUINED[i].type == BUILDING_WAREHOUSE ? 1 : 2;
        for (int by_fire = 0; by_fire < ways; by_fire++) {
            // what a warehouse allows in place of repairing is tried on its own
            partner_with_ruin last = RUINED[i].type == BUILDING_WAREHOUSE ? CLEARS_THE_REST : REPAIRS_AND_DEMOLISHES;
            for (partner_with_ruin partner = LEAVES_IT; partner <= last; partner++) {
                int result = try_partial_clear(&RUINED[i], by_fire, partner, &failed);
                if (result < 0) {
                    return -1;
                }
                wanted++;
                runs += result;
            }
        }
        for (int shared = 0; RUINED[i].type == BUILDING_WAREHOUSE && shared < 2; shared++) {
            int result = try_cleared_warehouse(&RUINED[i], shared, &failed);
            if (result < 0) {
                return -1;
            }
            wanted++;
            runs += result;
        }
    }
    building_construction_set_shared(0);
    failed += wanted - runs;
    printf("headless: undo of partly cleared rubble tried %d of %d times, %d failures\n", runs, wanted, failed);
    return failed;
}

// Whether the one record that stands for every wall or aqueduct tile is as it was
static int is_record_unharmed(unsigned int id, int instances)
{
    // as the following ticks would
    building_update_state();
    building_update_state();
    const building *b = building_get(id);
    return (b->state == BUILDING_STATE_IN_USE || b->state == BUILDING_STATE_CREATED) &&
        b->subtype.instances == instances;
}

// An enemy brings down a tile of wall or aqueduct, which is then cleared and brought back
static int check_undo_shared_ruin(void)
{
    static const int RUINED[] = { 2, 3 }; // wall and aqueduct
    int runs = 0, failed = 0;
    for (int shared = 0; shared < 2; shared++) {
        const char *who = shared ? "sharing" : "alone";
        for (int i = 0; i < COUNT_OF(RUINED); i++) {
            const tool *t = &TOOLS[RUINED[i]];
            building_rotation_settings rotation = { 0, 0, 1 };
            building_construction_set_shared(0);
            if (!load_city_for(t->type)) {
                return -1;
            }
            seed = options->clock_seed * 11003u + i;
            int tile = 0;
            for (int attempt = 0; attempt < MAX_CANDIDATES && !tile; attempt++) {
                int x, y;
                if (!pick_anchor(ON_OPEN_LAND, &x, &y)) {
                    break;
                }
                drag d;
                random_drag(t, x, y, &d);
                build(t->type, &d);
                int offset = map_grid_offset(d.x0, d.y0);
                if (map_building_at(offset) && building_get(map_building_at(offset))->type == t->type) {
                    tile = offset;
                }
            }
            if (!tile) {
                printf("UNDO ruined %s %s: nowhere to build one\n", t->name, who);
                failed++;
                continue;
            }
            run_tick();
            int x = map_grid_offset_to_x(tile);
            int y = map_grid_offset_to_y(tile);
            unsigned int id = map_building_at(tile);
            building_destroy_by_enemy(x, y, tile);
            building_update_state();
            if (!map_terrain_is(tile, TERRAIN_RUBBLE) || map_building_rubble_building_id(tile) != id) {
                printf("UNDO ruined %s %s: no rubble naming it was left\n", t->name, who);
                failed++;
                continue;
            }
            int instances = building_get(id)->subtype.instances;
            building_construction_set_shared(shared);
            const tool *clear = &TOOLS[CLEAR_TOOL];
            drag one = { x, y, x, y };
            if (shared) {
                build_as(0, clear, &one, &rotation);
            } else {
                build_with(DIRECTLY, clear, &one, &rotation, BUILDING_CONSTRUCTION_ASK_NOTHING, 0, 0);
            }
            if (map_terrain_is(tile, TERRAIN_RUBBLE) || !can_undo_now(shared)) {
                printf("UNDO ruined %s %s: clearing it failed or cannot be undone\n", t->name, who);
                failed++;
                continue;
            }
            runs++;
            if (!is_record_unharmed(id, instances)) {
                printf("UNDO ruined %s %s: clearing the rubble harmed the record of all of them\n", t->name, who);
                failed++;
            }
            if (!can_undo_now(shared)) {
                printf("UNDO ruined %s %s: undo was over before it was tried\n", t->name, who);
                failed++;
                continue;
            }
            if (shared) {
                if (!undo_as(0)) {
                    printf("UNDO ruined %s %s: undo was refused\n", t->name, who);
                    failed++;
                    continue;
                }
            } else {
                game_undo_perform();
            }
            if (!map_terrain_is(tile, TERRAIN_RUBBLE) || map_building_rubble_building_id(tile) != id) {
                printf("UNDO ruined %s %s: undo did not bring back rubble that can be repaired\n", t->name, who);
                failed++;
            }
            if (!is_record_unharmed(id, instances)) {
                printf("UNDO ruined %s %s: undo harmed the record of all of them\n", t->name, who);
                failed++;
            }
        }
    }
    building_construction_set_shared(0);
    printf("headless: undo of a ruined wall or aqueduct tried %d of 4 times, %d failures\n", runs, failed);
    return failed;
}

#define RUIN_TILES 3

typedef struct {
    int tiles; // how many aqueduct tiles there are
    int offset[GRID_SIZE * GRID_SIZE];
    int terrain[GRID_SIZE * GRID_SIZE];
    int image[GRID_SIZE * GRID_SIZE];
} aqueducts;

static int ground_of(int offset)
{
    return map_terrain_get(offset) & ~(TERRAIN_RESERVOIR_RANGE | TERRAIN_FOUNTAIN_RANGE);
}

// Every aqueduct tile as it looks with the water where it now reaches
static void take_aqueducts(aqueducts *a)
{
    map_water_supply_update_reservoir_fountain();
    int width, height;
    map_grid_size(&width, &height);
    a->tiles = 0;
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            int offset = map_grid_offset(x, y);
            if (map_terrain_is(offset, TERRAIN_AQUEDUCT)) {
                a->offset[a->tiles] = offset;
                a->terrain[a->tiles] = ground_of(offset);
                a->image[a->tiles] = map_image_at(offset);
                a->tiles++;
            }
        }
    }
}

// The longest straight run, up to RUIN_TILES, of aqueduct tiles with no road or highway under them
static int pick_aqueduct_run(const aqueducts *a, drag *area, int *run)
{
    int best = 0;
    for (int i = 0; i < a->tiles && best < RUIN_TILES; i++) {
        for (int down = 0; down < 2 && best < RUIN_TILES; down++) {
            int x = map_grid_offset_to_x(a->offset[i]);
            int y = map_grid_offset_to_y(a->offset[i]);
            int length = 0;
            while (length < RUIN_TILES) {
                int offset = map_grid_offset(x + (down ? 0 : length), y + (down ? length : 0));
                if (!map_terrain_is(offset, TERRAIN_AQUEDUCT) ||
                    map_terrain_is(offset, TERRAIN_ROAD | TERRAIN_HIGHWAY)) {
                    break;
                }
                length++;
            }
            if (length > best) {
                best = length;
                *area = (drag) { x, y, x + (down ? 0 : length - 1), y + (down ? length - 1 : 0) };
                for (int n = 0; n < length; n++) {
                    run[n] = map_grid_offset(x + (down ? 0 : n), y + (down ? n : 0));
                }
            }
        }
    }
    return best;
}

typedef enum {
    REPAIR_ALONE,
    REPAIR_SHARING,
    REPAIR_DECLINED,
    REPAIR_WITHOUT_THE_FIX
} repair_case;

// Enemies bring down a few tiles of aqueduct, which the repair tool is then dragged over
static int try_aqueduct_repair(repair_case how, int *failed)
{
    static const char *NAME[] = { "alone", "sharing", "declined", "without the fix" };
    static aqueducts before, after;
    building_rotation_settings rotation = { 0, 0, 1 };
    building_construction_set_shared(0);
    if (!load_city_for(BUILDING_AQUEDUCT)) {
        return -1;
    }
    take_aqueducts(&before);
    seed = options->clock_seed * 13001u;
    for (int attempt = 0; attempt < MAX_CANDIDATES && !before.tiles; attempt++) {
        int x, y;
        if (!pick_anchor(ON_OPEN_LAND, &x, &y)) {
            break;
        }
        drag d;
        random_drag(&TOOLS[3], x, y, &d);
        build(BUILDING_AQUEDUCT, &d);
        take_aqueducts(&before);
    }
    drag area;
    int run[RUIN_TILES];
    int length = pick_aqueduct_run(&before, &area, run);
    if (!length) {
        return 0;
    }
    unsigned int id = map_building_at(run[0]);
    int instances = building_get(id)->subtype.instances;
    for (int i = 0; i < length; i++) {
        building_destroy_by_enemy(map_grid_offset_to_x(run[i]), map_grid_offset_to_y(run[i]), run[i]);
    }
    building_update_state();
    int price = 0;
    for (int i = 0; i < length; i++) {
        if (!map_terrain_is(run[i], TERRAIN_RUBBLE) || map_building_rubble_building_id(run[i]) != id) {
            printf("REPAIR aqueduct %s: no rubble naming it was left\n", NAME[how]);
            (*failed)++;
            return 1;
        }
        price += building_repair_cost_at(run[i]);
    }
    // let go of the button, the tool also takes its own price, whatever is answered
    int fee = model_get_building(BUILDING_REPAIR_LAND)->cost;
    int fixed = config_get(CONFIG_GP_FIX_AQUEDUCT_REPAIR);
    config_set(CONFIG_GP_FIX_AQUEDUCT_REPAIR, how != REPAIR_WITHOUT_THE_FIX);
    int money = city_finance_treasury();
    const tool *repair = &TOOLS[REPAIR_TOOL];
    if (how == REPAIR_SHARING) {
        building_construction_set_shared(1);
        build_as(1, repair, &area, &rotation);
    } else {
        building_construction_question answer =
            how == REPAIR_DECLINED ? BUILDING_CONSTRUCTION_ASK_NOTHING : BUILDING_CONSTRUCTION_ASK_REPAIR;
        build_with(DIRECTLY, repair, &area, &rotation, answer, 0, 0);
    }
    int charged = money - city_finance_treasury();
    config_set(CONFIG_GP_FIX_AQUEDUCT_REPAIR, fixed);
    building_construction_set_shared(0);

    if (how == REPAIR_DECLINED || how == REPAIR_WITHOUT_THE_FIX) {
        for (int i = 0; i < length; i++) {
            if (!map_terrain_is(run[i], TERRAIN_RUBBLE) || map_terrain_is(run[i], TERRAIN_AQUEDUCT) ||
                map_building_at(run[i])) {
                printf("REPAIR aqueduct %s: a ruined tile changed\n", NAME[how]);
                (*failed)++;
            }
        }
        if (charged != fee || !is_record_unharmed(id, instances - length)) {
            printf("REPAIR aqueduct %s: charged %d, or the record of all of them changed\n", NAME[how], charged);
            (*failed)++;
        }
        return 1;
    }
    if (charged != price + fee) {
        printf("REPAIR aqueduct %s: offered %d tiles for %d, charged %d\n", NAME[how], length, price, charged - fee);
        (*failed)++;
    }
    for (int i = 0; i < length; i++) {
        if (map_building_at(run[i]) != id || map_building_rubble_building_id(run[i])) {
            printf("REPAIR aqueduct %s: tile %d of %d was not put back\n", NAME[how], i + 1, length);
            (*failed)++;
        }
    }
    take_aqueducts(&after);
    if (after.tiles != before.tiles || memcmp(after.offset, before.offset, before.tiles * sizeof(int)) ||
        memcmp(after.terrain, before.terrain, before.tiles * sizeof(int)) ||
        memcmp(after.image, before.image, before.tiles * sizeof(int))) {
        printf("REPAIR aqueduct %s: the aqueducts or their water are not as before the attack\n", NAME[how]);
        (*failed)++;
    }
    for (int i = 0; i < 20; i++) {
        run_tick();
    }
    // the city goes on by itself, and may bring down another tile of aqueduct somewhere else
    int lost = 0, held = 1;
    for (int i = 0; i < before.tiles; i++) {
        lost += !map_terrain_is(before.offset[i], TERRAIN_AQUEDUCT);
    }
    for (int i = 0; i < length; i++) {
        held &= map_terrain_is(run[i], TERRAIN_AQUEDUCT) && map_building_at(run[i]) == id;
    }
    if (!held || !is_record_unharmed(id, instances - lost)) {
        printf("REPAIR aqueduct %s: it did not last\n", NAME[how]);
        (*failed)++;
    }
    return 1;
}

static int check_aqueduct_repair(void)
{
    int runs = 0, failed = 0;
    for (repair_case how = REPAIR_ALONE; how <= REPAIR_WITHOUT_THE_FIX; how++) {
        int result = try_aqueduct_repair(how, &failed);
        if (result < 0) {
            return -1;
        }
        runs += result;
    }
    printf("headless: repair of a ruined aqueduct tried %d of 4 times, %d failures\n", runs, failed);
    return failed;
}

/**
 * The other player builds next to or across a build before it is taken back: everything that the
 * build changed has to be as before it, everything else as the two left it
 *
 * @return -1 if the run could not be done, 0 if there was nothing to try, 1 if refused, otherwise 2
 */
static int check_undo_adjacent(const undo_case *c, int n, int *failed)
{
    static ground untouched, mine, expected;
    static leftovers left;
    int found = find_leftovers(c->tool->type, c, &left);
    if (found <= 0) {
        return found;
    }
    if (!load_shared_city(c->tool->type)) {
        return -1;
    }
    take_ground(&untouched);
    if (!build_as(0, c->tool, &c->drag, &c->rotation) || !game_shared_undo_is_available(0)) {
        return 0;
    }
    take_ground(&mine);
    undo_case near = *c;
    int built = 0;
    for (int i = 0; i < COUNT_OF(PARTNER_TOOLS) && !built; i++) {
        near.tool = &TOOLS[PARTNER_TOOLS[(n + i) % COUNT_OF(PARTNER_TOOLS)]];
        random_drag(near.tool, c->drag.x0, c->drag.y0, &near.drag);
        built = build_as(1, near.tool, &near.drag, &near.rotation);
    }
    if (!built) {
        return 0;
    }
    take_ground(&expected);
    int storages, rubble, storages_before, rubble_before;
    count_loose_ends(&storages_before, &rubble_before);
    if (!undo_as(0)) {
        return 1;
    }
    for (int i = 0; i < GRID_SIZE * GRID_SIZE; i++) {
        if (mine.terrain[i] != untouched.terrain[i] || mine.plaza[i] != untouched.plaza[i] ||
            mine.building[i] != untouched.building[i]) {
            expected.terrain[i] = untouched.terrain[i];
            expected.plaza[i] = untouched.plaza[i];
            expected.building[i] = untouched.building[i];
            expected.state[i] = untouched.state[i];
        }
    }
    expected.treasury += untouched.treasury - mine.treasury;
    expect_leftovers(&expected, &left);
    if (!is_expected_ground(&expected)) {
        *failed += undo_failure(c, "undoing it next to the other's build did not leave just that");
        undo_failure(&near, "was the other's build");
    }
    count_loose_ends(&storages, &rubble);
    if (storages > storages_before || rubble > rubble_before) {
        *failed += undo_failure(c, "undoing it left storage or rubble mixed up");
        undo_failure(&near, "was the other's build");
    }
    for (int tick = 0; tick < AFTER_TICKS; tick++) {
        run_tick();
    }
    return 2;
}

static int check_undo_cases(void)
{
    if (!load_city()) {
        return -1;
    }
    printf("headless: the city has %d buildings and %d people\n", building_count() - 1, city_population());
    int failed = check_undo_lasts();
    if (failed < 0) {
        return -1;
    }
    for (int i = 0; i < COUNT_OF(COVERINGS); i++) {
        int result = check_covering(&COVERINGS[i]);
        if (result < 0) {
            return -1;
        }
        failed += result;
    }
    int storage = check_undo_storage();
    if (storage < 0) {
        return -1;
    }
    int rubble = check_undo_rubble();
    if (rubble < 0) {
        return -1;
    }
    int repair = check_undo_repair();
    if (repair < 0) {
        return -1;
    }
    int shared_ruin = check_undo_shared_ruin();
    if (shared_ruin < 0) {
        return -1;
    }
    building_construction_set_shared(0);
    return failed + storage + rubble + repair + shared_ruin;
}

// What a player sees of each tile, which the hashes leave out because it depends on their side
typedef struct {
    unsigned int image[GRID_SIZE * GRID_SIZE];
    int sprite[GRID_SIZE * GRID_SIZE];
    uint8_t draw_tile[GRID_SIZE * GRID_SIZE];
} picture;

static void take_picture(picture *p)
{
    for (int i = 0; i < GRID_SIZE * GRID_SIZE; i++) {
        map_tile_values values;
        map_tile_values_get(i, 0, &values);
        p->image[i] = values.image;
        p->sprite[i] = map_is_bridge(i) ? values.sprite : 0;
        p->draw_tile[i] = map_property_is_draw_tile(i) != 0;
    }
}

static int compare_picture(const picture *expected)
{
    static picture now;
    take_picture(&now);
    int differing = 0;
    for (int i = 0; i < GRID_SIZE * GRID_SIZE; i++) {
        if (now.image[i] != expected->image[i] || now.sprite[i] != expected->sprite[i] ||
            now.draw_tile[i] != expected->draw_tile[i]) {
            if (differing++ < 4) {
                printf("  tile (%d,%d): image %u for %u, bridge %d for %d, draw tile %d for %d\n",
                    map_grid_offset_to_x(i), map_grid_offset_to_y(i), now.image[i], expected->image[i],
                    now.sprite[i], expected->sprite[i], now.draw_tile[i], expected->draw_tile[i]);
            }
        }
    }
    if (differing) {
        printf("  %d tiles look different\n", differing);
    }
    return !differing;
}

static void turn_own_view(int turns)
{
    for (int i = 0; i < turns; i++) {
        game_orientation_rotate_left();
    }
}

// Turning one's own view between a build and taking it back, or in the middle of a drag, changes
// nothing but the side it is all seen from
static int check_undo_turned(const undo_case *c, int n, int *failed)
{
    static sample expected, current;
    static picture expected_picture;
    int turns = 1 + n % 3;
    if (!load_shared_city(c->tool->type)) {
        return -1;
    }
    if (!city_view_is_own()) {
        return 0;
    }
    if (!build_as(0, c->tool, &c->drag, &c->rotation) || !game_shared_undo_is_available(0) || !undo_as(0)) {
        return 0;
    }
    // some tiles take the next of several pictures each time the map is turned, so turn as often
    // as taking back after turning does
    int built_facing = city_view_orientation();
    turn_own_view(turns);
    int orientation = city_view_orientation();
    game_orientation_face(built_facing);
    game_orientation_face(orientation);
    take_sample(&expected);
    take_picture(&expected_picture);

    if (!load_shared_city(c->tool->type)) {
        return -1;
    }
    if (!build_as(0, c->tool, &c->drag, &c->rotation)) {
        return 0;
    }
    turn_own_view(turns);
    if (!undo_as(0)) {
        *failed += undo_failure(c, "refused after turning");
        return 1;
    }
    take_sample(&current);
    if (city_view_orientation() != orientation || !is_same_sample(&current, &expected)) {
        *failed += undo_failure(c, "after turning, not the city that undoing before turning leaves");
    }
    if (!compare_picture(&expected_picture)) {
        *failed += undo_failure(c, "after turning, looks unlike undoing before turning");
    }

    // a drag held while turning, then given up
    if (!load_shared_city(c->tool->type)) {
        return -1;
    }
    turn_own_view(turns);
    take_sample(&expected);
    take_picture(&expected_picture);
    if (!load_shared_city(c->tool->type)) {
        return -1;
    }
    start_turned_drag(c->tool->type, &c->drag, &c->rotation);
    turn_own_view(turns);
    building_construction_cancel();
    building_construction_clear_type();
    building_rotation_reset_rotation();
    take_sample(&current);
    if (!is_same_sample(&current, &expected)) {
        *failed += undo_failure(c, "turning in a drag changed the city");
    }
    if (!compare_picture(&expected_picture)) {
        *failed += undo_failure(c, "turning in a drag left the map looking wrong");
    }
    return 1;
}

static int check_shared_undo(void)
{
    int turned = 0;
    int alone = 0, apart = 0, touched = 0, skipped = 0, adjacent = 0, refused = 0, failed = 0;
    for (int i = 0; i < COUNT_OF(TOOLS); i++) {
        undo_case c = { &TOOLS[i] };
        int tested = 0;
        seed = options->clock_seed * 2953u + i * 173u;
        for (int n = 0; n < BUILD_CANDIDATES && tested < DRAGS_PER_TOOL; n++) {
            building_construction_set_shared(0);
            if (!load_city_for(c.tool->type)) {
                return -1;
            }
            if (!building_menu_is_enabled(c.tool->type)) {
                break;
            }
            int x, y;
            int turn = pick(4);
            if (building_is_fort(c.tool->type)) {
                if (!pick_fort_site(turn, &x, &y)) {
                    continue;
                }
            } else if (c.tool->type == BUILDING_HIPPODROME) {
                turn = 0;
                if (!pick_hippodrome_site(pick(20), &x, &y) && !pick_hippodrome_site(0, &x, &y)) {
                    break;
                }
            } else if (!pick_anchor(c.tool->area, &x, &y) &&
                (c.tool->area != NEAR_BUILDINGS || !pick_anchor(ON_OPEN_LAND, &x, &y))) {
                break;
            }
            random_drag(c.tool, x, y, &c.drag);
            c.rotation = (building_rotation_settings) { turn, pick(4), 1 + pick(2) };
            int result = check_undo_alone(&c, n, &failed);
            if (result < 0) {
                return -1;
            }
            if (!result) {
                continue;
            }
            tested++;
            alone++;
            result = check_undo_turned(&c, n, &failed);
            if (result < 0) {
                return -1;
            }
            turned += result;
            result = check_undo_apart(&c, &failed);
            if (result < 0) {
                return -1;
            }
            apart += result;
            skipped += !result;
            result = check_undo_touched(&c, &failed);
            if (result < 0) {
                return -1;
            }
            touched += result;
            skipped += !result;
            result = check_undo_adjacent(&c, n, &failed);
            if (result < 0) {
                return -1;
            }
            adjacent += result == 2;
            refused += result == 1;
            skipped += !result;
            fflush(stdout);
        }
        printf("UNDO %s: %d builds undone\n", c.tool->name, tested);
    }
    int ends = check_undo_ends();
    building_construction_set_shared(0);
    if (ends < 0) {
        return -1;
    }
    failed += ends;
    int cases = check_undo_cases();
    if (cases < 0) {
        return -1;
    }
    failed += cases;
    printf("headless: undo tested %d times alone, %d times with the other building elsewhere, "
        "%d times with the other clearing it, %d times next to the other (%d more refused), "
        "%d times not possible to set up, %d times after turning, %d failures\n",
        alone, apart, touched, adjacent, refused, skipped, turned, failed);
    fflush(stdout);
    return failed;
}

int game_headless_preview_run(const headless_options *headless)
{
    // samples of a lone and a shared city are compared with each other
    game_file_io_hash_always_masks_view(1);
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
    int undo_failures = check_shared_undo();
    if (undo_failures < 0) {
        return 2;
    }
    build_failures += undo_failures;
    int repair_failures = check_aqueduct_repair();
    if (repair_failures < 0) {
        return 2;
    }
    build_failures += repair_failures;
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
