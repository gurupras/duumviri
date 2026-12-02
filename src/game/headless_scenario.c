#include "headless_scenario.h"

#include "building/building.h"
#include "building/construction.h"
#include "building/menu.h"
#include "building/properties.h"
#include "city/buildings.h"
#include "city/finance.h"
#include "city/warning.h"
#include "core/encoding.h"
#include "core/config.h"
#include "core/direction.h"
#include "figure/action.h"
#include "figure/figure.h"
#include "figure/movement.h"
#include "game/command.h"
#include "map/bridge.h"
#include "map/building.h"
#include "map/figure.h"
#include "map/grid.h"
#include "map/road_access.h"
#include "map/terrain.h"
#include "map/tiles.h"
#include "map/water.h"
#include "scenario/allowed_building.h"
#include "scenario/map.h"

#include <stdio.h>

// A city with everything in it whose look or place depends on the side a player faces:
// walls, towers with sentries, gatehouses, an arch, a hippodrome with horses, bridges with
// walkers on their ramps, docks, wharfs, shipyards, forts, farms with carts.
// Every build is issued as a command from a side that changes with each one, so a city
// played from any side must come out the same.

#define WIDTH 40
#define HEIGHT 36
#define NATURAL (TERRAIN_TREE | TERRAIN_SHRUB | TERRAIN_ROCK | TERRAIN_MEADOW)

static struct {
    int print;
    int issued;
    int views_used;
} data;

static int count_of(building_type type)
{
    int count = 0;
    for (int i = 1; i < building_count(); i++) {
        const building *b = building_get(i);
        if ((b->state == BUILDING_STATE_IN_USE || b->state == BUILDING_STATE_CREATED) && b->type == type) {
            count++;
        }
    }
    return count;
}

// Issues a build as a player who looks from the next side; returns whether a building of the type appeared
static int build_ex(building_type type, int x1, int y1, int x2, int y2, int rotation, int variant, int road_orientation)
{
    int before = count_of(type);
    int view = (data.issued++ % 4) * 2;
    game_command command = { GAME_COMMAND_BUILD };
    command.args[GAME_COMMAND_BUILD_TYPE] = type;
    command.args[GAME_COMMAND_BUILD_START] = map_grid_offset(x1, y1);
    command.args[GAME_COMMAND_BUILD_END] = map_grid_offset(x2, y2);
    command.args[GAME_COMMAND_BUILD_ROTATION] = rotation;
    command.args[GAME_COMMAND_BUILD_VARIANT] = variant;
    command.args[GAME_COMMAND_BUILD_ROAD_ORIENTATION] = GAME_COMMAND_PAIR(view / 2, road_orientation);
    command.args[GAME_COMMAND_BUILD_CONFIRMED] = 0;
    city_warning_clear_all();
    int applied = game_command_execute(&command);
    char why[200] = "";
    if (!applied && x1 == x2 && y1 == y2) {
        int warning = 0;
        building_construction_set_type(type, 0);
        int ok = building_construction_can_place_on_terrain(x1, y1, &warning);
        building_construction_clear_type();
        snprintf(why, sizeof(why), "terrain %s, warning %d, menu %d", ok ? "ok" : "no", warning, building_menu_is_enabled(type));
    }
    int appeared = count_of(type) > before;
    if (data.print) {
        int at = map_building_at(map_grid_offset(x2, y2));
        printf("SCENARIO type %d at %d,%d-%d,%d rotation %d view %d: %s%s%s\n",
            type, x1, y1, x2, y2, rotation, view, applied ? (appeared ? "built" : "applied") : "refused",
            *why ? " because " : "", why);
        (void) at;
    }
    return applied;
}

static int build(building_type type, int x, int y)
{
    return build_ex(type, x, y, x, y, 0, 0, 1);
}

static int drag(building_type type, int x1, int y1, int x2, int y2)
{
    return build_ex(type, x1, y1, x2, y2, 0, 0, 1);
}

// Tries places around the one wanted, the way a player moves the cursor until the building fits
static int build_near_ex(building_type type, int x, int y, int rotation)
{
    for (int radius = 0; radius <= 3; radius++) {
        for (int dy = -radius; dy <= radius; dy++) {
            for (int dx = -radius; dx <= radius; dx++) {
                if ((dx == -radius || dx == radius || dy == -radius || dy == radius) &&
                    build_ex(type, x + dx, y + dy, x + dx, y + dy, rotation, 0, 1)) {
                    return 1;
                }
            }
        }
    }
    return 0;
}

static void staff(building_type type)
{
    for (int i = 1; i < building_count(); i++) {
        building *b = building_get(i);
        if (b->state == BUILDING_STATE_IN_USE && b->type == type) {
            b->num_workers = model_get_building(type)->laborers;
        }
    }
}

// Natural ground only, and nothing built, in the area
static int is_natural_area(int x0, int y0, int w, int h)
{
    for (int y = y0; y < y0 + h; y++) {
        for (int x = x0; x < x0 + w; x++) {
            if (!map_grid_is_inside(x, y, 1) || (map_terrain_get(map_grid_offset(x, y)) & ~NATURAL) ||
                map_has_figure_at(map_grid_offset(x, y))) {
                return 0;
            }
        }
    }
    return 1;
}

static int find_ground(int *x_found, int *y_found)
{
    int width, height;
    map_grid_size(&width, &height);
    for (int y = 8; y < height - HEIGHT - 8; y += 2) {
        for (int x = 8; x < width - WIDTH - 8; x += 2) {
            if (is_natural_area(x, y, WIDTH, HEIGHT)) {
                *x_found = x;
                *y_found = y;
                return 1;
            }
        }
    }
    return 0;
}

static void clear_ground(int x0, int y0)
{
    for (int y = y0; y < y0 + HEIGHT; y++) {
        for (int x = x0; x < x0 + WIDTH; x++) {
            map_terrain_set(map_grid_offset(x, y), 0);
        }
    }
    map_tiles_update_region_empty_land(x0, y0, x0 + WIDTH, y0 + HEIGHT);
}

static void build_compound(int x0, int y0)
{
    // roads: one across, one down the middle inside the wall, one below for the rest
    drag(BUILDING_ROAD, x0, y0 + 13, x0 + 39, y0 + 13);
    drag(BUILDING_ROAD, x0 + 20, y0 + 4, x0 + 20, y0 + 22);
    drag(BUILDING_ROAD, x0, y0 + 26, x0 + 39, y0 + 26);
    drag(BUILDING_ROAD, x0 + 20, y0 + 13, x0 + 20, y0 + 26);
    drag(BUILDING_ROAD, x0 + 19, y0 + 26, x0 + 19, y0 + 35);
    drag(BUILDING_ROAD, x0 + 29, y0 + 26, x0 + 29, y0 + 35);
    drag(BUILDING_ROAD, x0 + 9, y0 + 6, x0 + 31, y0 + 6);
    drag(BUILDING_ROAD, x0 + 9, y0 + 20, x0 + 31, y0 + 20);
    drag(BUILDING_ROAD, x0 + 9, y0 + 6, x0 + 9, y0 + 20);
    drag(BUILDING_ROAD, x0 + 31, y0 + 6, x0 + 31, y0 + 20);

    // the wall, open where the road crosses
    drag(BUILDING_WALL, x0 + 6, y0 + 3, x0 + 34, y0 + 3);
    drag(BUILDING_WALL, x0 + 6, y0 + 23, x0 + 34, y0 + 23);
    drag(BUILDING_WALL, x0 + 6, y0 + 3, x0 + 6, y0 + 11);
    drag(BUILDING_WALL, x0 + 6, y0 + 15, x0 + 6, y0 + 23);
    drag(BUILDING_WALL, x0 + 34, y0 + 3, x0 + 34, y0 + 11);
    drag(BUILDING_WALL, x0 + 34, y0 + 15, x0 + 34, y0 + 23);

    // a gatehouse on each road through it, one of them facing the other way
    build_ex(BUILDING_GATEHOUSE, x0 + 5, y0 + 12, x0 + 5, y0 + 12, 0, 0, 1);
    build_ex(BUILDING_GATEHOUSE, x0 + 33, y0 + 12, x0 + 33, y0 + 12, 0, 0, 1);
    build_ex(BUILDING_TRIUMPHAL_ARCH, x0 + 37, y0 + 12, x0 + 37, y0 + 12, 0, 0, 1);

    // towers on the wall, which the sentries stand on
    static const int TOWER_X[] = { 6, 33, 6, 33, 19, 19 };
    static const int TOWER_Y[] = { 3, 3, 22, 22, 3, 22 };
    for (int i = 0; i < 6; i++) {
        for (int dx = 0; dx >= -1; dx--) {
            for (int dy = 0; dy >= -1; dy--) {
                if (build(BUILDING_TOWER, x0 + TOWER_X[i] + dx, y0 + TOWER_Y[i] + dy)) {
                    dx = dy = -2;
                }
            }
        }
    }

    // soldiers for the towers
    build_near_ex(BUILDING_MESS_HALL, x0 + 21, y0 + 17, 0);
    build_near_ex(BUILDING_BARRACKS, x0 + 21, y0 + 7, 0);
    build_near_ex(BUILDING_PREFECTURE, x0 + 21, y0 + 15, 0);
    build_near_ex(BUILDING_FORT_LEGIONARIES, x0 + 20, y0 + 28, 0);
    build_near_ex(BUILDING_FORT_JAVELIN, x0 + 30, y0 + 28, 0);

    // the hippodrome, with the road along it
    build_near_ex(BUILDING_HIPPODROME, x0, y0 + 27, 0);

    // a farm on its meadow, and the granary its carts take the harvest to
    build_near_ex(BUILDING_FRUIT_FARM, x0 + 20, y0 + 32, 0);
    build_near_ex(BUILDING_GRANARY, x0 + 15, y0 + 27, 0);
    build_near_ex(BUILDING_MARKET, x0 + 24, y0 + 14, 0);
}

static void make_it_work(void)
{
    static const building_type TYPES[] = {
        BUILDING_BARRACKS, BUILDING_PREFECTURE, BUILDING_HIPPODROME, BUILDING_FRUIT_FARM, BUILDING_GRANARY,
        BUILDING_MARKET, BUILDING_FORT_LEGIONARIES, BUILDING_FORT_JAVELIN, BUILDING_DOCK, BUILDING_WHARF,
        BUILDING_SHIPYARD, BUILDING_TOWER, BUILDING_GATEHOUSE
    };
    for (unsigned int i = 0; i < sizeof(TYPES) / sizeof(TYPES[0]); i++) {
        staff(TYPES[i]);
    }
}

// Walkers roaming the roads, with the bridges among them
static void add_walkers(int x0, int y0)
{
    for (int i = 0; i < 8; i++) {
        int x = x0 + 4 + i * 4;
        int y = y0 + 13;
        figure *f = figure_create(FIGURE_LABOR_SEEKER, x, y, DIR_0_TOP);
        f->action_state = FIGURE_ACTION_125_ROAMING;
        figure_movement_init_roaming(f);
    }
}

static void add_walker_at(int x, int y)
{
    figure *f = figure_create(FIGURE_LABOR_SEEKER, x, y, DIR_0_TOP);
    f->action_state = FIGURE_ACTION_125_ROAMING;
    figure_movement_init_roaming(f);
}

// Bridges with walkers on them, and the ships' places
static void build_on_water(void)
{
    int width, height;
    map_grid_size(&width, &height);
    int low = 0, ship = 0;
    for (int y = 1; y < height - 1 && !(low && ship); y++) {
        for (int x = 1; x < width - 1 && !(low && ship); x++) {
            static grid_slice blocked;
            int length, direction;
            if (!map_terrain_is(map_grid_offset(x, y), TERRAIN_WATER) ||
                !map_bridge_calculate_length_direction(x, y, &length, &direction, &blocked)) {
                continue;
            }
            int is_ship = length >= 5 && !ship;
            int is_low = length >= 2 && length < 5 && !low;
            if (!is_ship && !is_low) {
                continue;
            }
            if (build(is_ship ? BUILDING_SHIP_BRIDGE : BUILDING_LOW_BRIDGE, x, y)) {
                low += is_low;
                ship += is_ship;
                int delta = map_grid_direction_delta(direction);
                int at = map_grid_offset(x, y);
                // a road at each end, and people on the bridge and its ramps
                for (int step = -2; step <= length + 1; step++) {
                    int offset = at + step * delta;
                    if (step < 0 || step >= length) {
                        build(BUILDING_ROAD, map_grid_offset_to_x(offset), map_grid_offset_to_y(offset));
                    } else {
                        add_walker_at(map_grid_offset_to_x(offset), map_grid_offset_to_y(offset));
                    }
                }
            }
        }
    }
    static const building_type PLACES[] = { BUILDING_DOCK, BUILDING_WHARF, BUILDING_SHIPYARD };
    int placed[3] = { 0, 0, 0 };
    for (int p = 0; p < 3; p++) {
        int size = building_properties_for_type(PLACES[p])->size;
        for (int y = 1; y < height - 4 && placed[p] < 2; y++) {
            for (int x = 1; x < width - 4 && placed[p] < 2; x++) {
                if (map_grid_is_inside(x, y, size) && !map_water_determine_orientation(x, y, size, 0, 0, 0, 1, 0) &&
                    build(PLACES[p], x, y)) {
                    placed[p]++;
                    x += 6;
                }
            }
        }
    }
    printf("SCENARIO water: %d low, %d ship bridge, %d docks, %d wharfs, %d shipyards\n",
        low, ship, placed[0], placed[1], placed[2]);
}

int game_headless_scenario_apply(int print)
{
    data.print = print;
    data.issued = 0;
    scenario_allowed_building_enable_all();
    for (int i = 0; i < 4; i++) {
        city_buildings_earn_triumphal_arch();
    }
    city_finance_process_sundry(-100000000);
    building_menu_update();

    printf("SCENARIO menu: wheat %d vegetable %d fruit %d pig %d clay %d pottery %d timber %d\n",
        building_menu_is_enabled(BUILDING_WHEAT_FARM), building_menu_is_enabled(BUILDING_VEGETABLE_FARM),
        building_menu_is_enabled(BUILDING_FRUIT_FARM), building_menu_is_enabled(BUILDING_PIG_FARM),
        building_menu_is_enabled(BUILDING_CLAY_PIT), building_menu_is_enabled(BUILDING_POTTERY_WORKSHOP),
        building_menu_is_enabled(BUILDING_TIMBER_YARD));
    int water = 0, size_x, size_y;
    map_grid_size(&size_x, &size_y);
    for (int y = 0; y < size_y; y++) {
        for (int x = 0; x < size_x; x++) {
            water += map_terrain_is(map_grid_offset(x, y), TERRAIN_WATER) != 0;
        }
    }
    printf("SCENARIO survey: %d water tiles, river entry %s\n", water, scenario_map_has_river_entry() ? "yes" : "no");
    int x0, y0;
    if (!find_ground(&x0, &y0)) {
        fprintf(stderr, "headless: scenario: no open ground for the compound\n");
        return 0;
    }
    clear_ground(x0, y0);
    config_set(CONFIG_GP_CH_MULTIPLE_BARRACKS, 1);
    for (int y = y0 + 31; y < y0 + 36; y++) {
        for (int x = x0 + 20; x < x0 + 29; x++) {
            map_terrain_set(map_grid_offset(x, y), TERRAIN_MEADOW);
        }
    }
    map_tiles_update_region_meadow(x0 + 20, y0 + 31, x0 + 29, y0 + 36);
    build_compound(x0, y0);
    build_on_water();
    make_it_work();
    add_walkers(x0, y0);
    printf("SCENARIO at %d,%d: %d walls, %d towers, %d gatehouses, %d arches, %d barracks, %d hippodromes, "
        "%d forts, %d farms, %d granaries\n", x0, y0, count_of(BUILDING_WALL), count_of(BUILDING_TOWER),
        count_of(BUILDING_GATEHOUSE), count_of(BUILDING_TRIUMPHAL_ARCH), count_of(BUILDING_BARRACKS),
        count_of(BUILDING_HIPPODROME), count_of(BUILDING_FORT_LEGIONARIES) + count_of(BUILDING_FORT_JAVELIN),
        count_of(BUILDING_FRUIT_FARM), count_of(BUILDING_GRANARY));
    fflush(stdout);
    return 1;
}

void game_headless_scenario_census(void)
{
    static const struct { figure_type type; const char *name; } KINDS[] = {
        { FIGURE_TOWER_SENTRY, "sentries" }, { FIGURE_HIPPODROME_HORSES, "horses" }, { FIGURE_CHARIOTEER, "charioteers" },
        { FIGURE_LABOR_SEEKER, "walkers" }, { FIGURE_CART_PUSHER, "carts" }, { FIGURE_FISHING_BOAT, "fishing boats" },
        { FIGURE_TRADE_SHIP, "trade ships" }, { FIGURE_INDIGENOUS_NATIVE, "natives" }
    };
    printf("CENSUS");
    for (unsigned int k = 0; k < sizeof(KINDS) / sizeof(KINDS[0]); k++) {
        int count = 0;
        for (unsigned int i = 1; i < figure_count(); i++) {
            const figure *f = figure_get(i);
            count += f->state == FIGURE_STATE_ALIVE && f->type == KINDS[k].type;
        }
        printf(" %d %s,", count, KINDS[k].name);
    }
    printf("\nTOWERS");
    for (int i = 1; i < building_count(); i++) {
        const building *b = building_get(i);
        if (b->type == BUILDING_TOWER || b->type == BUILDING_GATEHOUSE || b->type == BUILDING_BARRACKS || b->type == BUILDING_HIPPODROME) {
            printf(" [%d type %d state %d workers %d fig %d]", i, b->type, b->state, b->num_workers, b->figure_id);
        }
    }
    printf("\n towers %d, gatehouses %d, hippodromes %d, forts %d\n", count_of(BUILDING_TOWER), count_of(BUILDING_GATEHOUSE),
        count_of(BUILDING_HIPPODROME), count_of(BUILDING_FORT_LEGIONARIES) + count_of(BUILDING_FORT_JAVELIN));
    fflush(stdout);
}

void game_headless_scenario_tick(void)
{
    for (int i = 1; i < building_count(); i++) {
        building *b = building_get(i);
        if (b->state != BUILDING_STATE_IN_USE) {
            continue;
        }
        b->fire_risk = 0;
        b->damage_risk = 0;
        if (b->type == BUILDING_TOWER || b->type == BUILDING_BARRACKS || b->type == BUILDING_HIPPODROME) {
            b->num_workers = model_get_building(b->type)->laborers;
        }
    }
}
