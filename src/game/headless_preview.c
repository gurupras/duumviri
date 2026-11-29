#include "headless_preview.h"

#include "building/building.h"
#include "building/construction.h"
#include "building/destruction.h"
#include "building/menu.h"
#include "building/properties.h"
#include "building/rotation.h"
#include "building/type.h"
#include "core/array.h"
#include "core/direction.h"
#include "core/random.h"
#include "core/time.h"
#include "figure/action.h"
#include "figure/figure.h"
#include "figuretype/animal.h"
#include "game/command.h"
#include "game/file.h"
#include "game/file_io.h"
#include "game/tick.h"
#include "map/building.h"
#include "map/bridge.h"
#include "map/building_tiles.h"
#include "map/grid.h"
#include "map/property.h"
#include "map/routing_data.h"
#include "map/terrain.h"
#include "map/tiles.h"
#include "window/city.h"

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
static int play(const tool *t, const test_case *s, preview_mode mode, sample *samples, int *line)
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
            if (!load_city()) {
                return -1;
            }
            if (!building_menu_is_enabled(t->type)) {
                break;
            }
            int x, y;
            if (!pick_anchor(t->area, &x, &y) &&
                (t->area != NEAR_BUILDINGS || !pick_anchor(ON_OPEN_LAND, &x, &y))) {
                break;
            }
            drag d, other_drag;
            random_drag(t, x, y, &d);
            const tool *other = &TOOLS[PARTNER_TOOLS[n % COUNT_OF(PARTNER_TOOLS)]];
            random_drag(other, d.x0, d.y0, &other_drag);
            building_rotation_settings rotation = { pick(4), pick(4), 1 + pick(2) };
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

            if (!load_city()) {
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
        if (!load_city()) {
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
            if (!load_city()) {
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

int game_headless_preview_run(const headless_options *headless)
{
    options = headless;
    static sample samples[TICKS];
    int build_failures = check_build_commands();
    if (build_failures < 0) {
        return 2;
    }
    int animal_failures = check_animals();
    if (animal_failures < 0) {
        return 2;
    }
    build_failures += animal_failures;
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
