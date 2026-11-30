#include "headless_coop_builds.h"

#include "building/building.h"
#include "building/construction.h"
#include "building/construction_building.h"
#include "building/construction_clear.h"
#include "building/destruction.h"
#include "building/dock.h"
#include "building/menu.h"
#include "building/monument.h"
#include "building/properties.h"
#include "building/roadblock.h"
#include "building/rotation.h"
#include "building/variant.h"
#include "city/buildings.h"
#include "city/finance.h"
#include "city/resource.h"
#include "core/config.h"
#include "core/direction.h"
#include "empire/city.h"
#include "game/command.h"
#include "game/resource.h"
#include "map/bridge.h"
#include "map/building.h"
#include "map/grid.h"
#include "map/property.h"
#include "map/terrain.h"
#include "map/tiles.h"
#include "map/water.h"
#include "net/coop.h"
#include "scenario/allowed_building.h"

#include <stdio.h>
#include <string.h>

#define MAX_CASES 800
#define MAX_SPOTS 40
#define MAX_DEMOLISH_TRIES 4
// a bridge stays as long as anyone is on it
#define MAX_BRIDGE_DEMOLISH_TRIES 200
#define MAX_PARTS 3
// the city lives on during the check: someone may walk onto a spot, or a building may burn down
#define MAX_ATTEMPTS 3
// no building, with its surroundings, reaches further than this from where it was put
#define REACH 22
#define DRAG_TILES 3
#define MONEY 10000000
// more than every case and attempt together: one taken down counts as placed until the city notes it is gone
#define ARCHES 32
// The host is at most 128 steps ahead of this player, so a command that went unanswered for this many
// is lost. Counted in steps, as how long they take depends on the machine.
#define ANSWER_LIMIT_STEPS 400
#define SETTLE_STEPS 100

#define BUILT_TERRAIN (TERRAIN_BUILDING | TERRAIN_ROAD | TERRAIN_AQUEDUCT | TERRAIN_WALL | TERRAIN_GATEHOUSE | \
    TERRAIN_GARDEN | TERRAIN_HIGHWAY)

// what a case needs on the map before the thing itself is built
typedef enum {
    NEEDS_NOTHING,
    NEEDS_ROAD_UNDER, // a road where it goes
    NEEDS_WALL_UNDER, // walls where it goes
    NEEDS_BUILDING // another building somewhere else
} need_type;

typedef struct {
    building_type type;
    int rotation;
    need_type need;
    building_type needed;
} build_case;

// Something this player built and has to take down again
typedef struct {
    int x_min, y_min, x_max, y_max;
    building_construction_question question;
    int num_tiles;
    int tiles[(2 * REACH + 1) * (2 * REACH + 1)];
    int added[(2 * REACH + 1) * (2 * REACH + 1)];
} built_area;

typedef enum {
    STAGE_NEXT_CASE,
    STAGE_NEXT_PART,
    STAGE_BUILDING,
    STAGE_DEMOLISHING,
    STAGE_SETTLING,
    STAGE_DONE
} check_stage;

static struct {
    check_stage stage;
    build_case cases[MAX_CASES];
    int num_cases;
    int current;
    // the parts of the current case, in building order: what it needs, then the thing itself
    int part;
    int num_parts;
    building_type part_type[MAX_PARTS];
    built_area area[MAX_PARTS];
    int num_built;
    int spot_index;
    int spots_tried;
    int x, y;
    int demolish_tries;
    int case_failed;
    int attempt;
    int retrying;
    int placed;
    int failed;
    int not_offered;
    int had_one;
    int waiting;
    resource_type marker_resource;
    int marker;
    unsigned int asked_step;
    unsigned int settle_frames;
    int spots[GRID_SIZE * GRID_SIZE];
    int num_spots;
    uint32_t terrain_before[GRID_SIZE * GRID_SIZE];
    uint16_t building_before[GRID_SIZE * GRID_SIZE];
    uint8_t property_before[GRID_SIZE * GRID_SIZE];
} data;

static const char *name_of(building_type type)
{
    const char *name = building_properties_for_type(type)->event_data.attr;
    return name ? name : "unnamed";
}

void game_headless_coop_builds_prepare(void)
{
    // the view decides which way a building lies from the tile clicked
    game_command north = { GAME_COMMAND_SET_MAP_ORIENTATION, { DIR_0_TOP } };
    game_command_execute(&north);
    scenario_allowed_building_enable_all();
    for (int id = 0; id < empire_city_get_array_size(); id++) {
        empire_city *city = empire_city_get(id);
        if (city->in_use && city->type == EMPIRE_CITY_OURS) {
            for (resource_type resource = RESOURCE_MIN; resource < RESOURCE_MAX; resource++) {
                empire_city_change_selling_of_resource(city, resource, 1);
            }
        }
    }
    for (int i = 0; i < ARCHES; i++) {
        city_buildings_earn_triumphal_arch();
    }
    city_finance_process_sundry(-MONEY);
    building_menu_update();

    // something to repair
    int width, height;
    map_grid_size(&width, &height);
    for (int y = height / 4; y < height - 4; y++) {
        for (int x = width / 4; x < width - 4; x++) {
            if (map_tiles_are_clear(x - 1, y - 1, 3, TERRAIN_NOT_CLEAR, 1) &&
                building_construction_place_building(BUILDING_PREFECTURE, x, y, 1)) {
                building *b = building_get(map_building_at(map_grid_offset(x, y)));
                b->state = BUILDING_STATE_IN_USE;
                building_destroy_by_collapse(b);
                printf("BUILDS ruin at %d,%d\n", x, y);
                return;
            }
        }
    }
    printf("BUILDS no room for a ruin\n");
}

static int is_menu_header(building_type type)
{
    switch (type) {
        case BUILDING_MENU_FARMS:
        case BUILDING_MENU_RAW_MATERIALS:
        case BUILDING_MENU_WORKSHOPS:
        case BUILDING_MENU_SMALL_TEMPLES:
        case BUILDING_MENU_LARGE_TEMPLES:
        case BUILDING_MENU_FORT:
        case BUILDING_MENU_GRAND_TEMPLES:
        case BUILDING_MENU_PARKS:
        case BUILDING_MENU_TREES:
        case BUILDING_MENU_PATHS:
        case BUILDING_MENU_GOV_RES:
        case BUILDING_MENU_STATUES:
        case BUILDING_MENU_SHRINES:
        case BUILDING_MENU_GARDENS:
            return 1;
        default:
            return 0;
    }
}

static void add_case(building_type type, int rotation, need_type need, building_type needed)
{
    if (data.num_cases < MAX_CASES) {
        data.cases[data.num_cases++] = (build_case) { type, rotation, need, needed };
    }
}

static void list_cases(void)
{
    for (int sub = 0; sub < BUILD_MENU_MAX; sub++) {
        for (int item = 0; item < building_menu_count_all_items(sub); item++) {
            building_type type = building_menu_type(sub, item);
            // the clearing and repairing tools are what takes the others down, apart from one repair
            if (is_menu_header(type) || type == BUILDING_CLEAR_LAND || type == BUILDING_REPAIR_LAND) {
                continue;
            }
            if (!building_menu_is_enabled(type)) {
                printf("BUILDS %s (%d): not offered in this city\n", name_of(type), type);
                data.not_offered++;
                continue;
            }
            need_type need = NEEDS_NOTHING;
            building_type needed = BUILDING_NONE;
            if (type == BUILDING_ROADBLOCK || type == BUILDING_PLAZA) {
                need = NEEDS_ROAD_UNDER;
            } else if (building_is_fort(type)) {
                need = NEEDS_BUILDING;
                needed = BUILDING_MESS_HALL;
            } else if (type == BUILDING_CITY_MINT) {
                need = NEEDS_BUILDING;
                needed = BUILDING_SENATE;
            } else if (type == BUILDING_HIGHWAY_STATION) {
                need = NEEDS_BUILDING;
                needed = BUILDING_WORKCAMP;
            }
            int rotations = building_rotation_type_has_rotations(type) ? 4 : 1;
            for (int rotation = 0; rotation < rotations; rotation++) {
                add_case(type, rotation, need, needed);
            }
            // these also go on top of something
            if (type == BUILDING_TOWER || type == BUILDING_GATEHOUSE) {
                add_case(type, 0, NEEDS_WALL_UNDER, BUILDING_NONE);
            }
            if (type == BUILDING_GATEHOUSE || type == BUILDING_TRIUMPHAL_ARCH) {
                for (int rotation = 0; rotation < 2; rotation++) {
                    add_case(type, rotation, NEEDS_ROAD_UNDER, BUILDING_NONE);
                }
            }
        }
    }
    // early missions have no repair tool
    if (building_menu_is_enabled(BUILDING_REPAIR_LAND)) {
        add_case(BUILDING_REPAIR_LAND, 0, NEEDS_NOTHING, BUILDING_NONE);
    }
}

// Tiles to try, from the middle of the map outwards
static void list_spots(void)
{
    int width, height;
    map_grid_size(&width, &height);
    for (int ring = 0; ring < GRID_SIZE; ring++) {
        for (int y = height / 2 - ring; y <= height / 2 + ring; y++) {
            for (int x = width / 2 - ring; x <= width / 2 + ring; x++) {
                int on_ring = y == height / 2 - ring || y == height / 2 + ring ||
                    x == width / 2 - ring || x == width / 2 + ring;
                if (on_ring && x >= 0 && y >= 0 && x < width && y < height) {
                    data.spots[data.num_spots++] = map_grid_offset(x, y);
                }
            }
        }
    }
}

static int size_of(building_type type)
{
    if (type == BUILDING_WAREHOUSE) {
        return 3;
    }
    if (type == BUILDING_DRAGGABLE_RESERVOIR) {
        return 3;
    }
    if (type == BUILDING_HIGHWAY) {
        return 2;
    }
    int size = building_properties_for_type(type)->size;
    return size > 0 ? size : 1;
}

static int is_dragged(building_type type)
{
    building_construction_set_type(type, 0);
    int dragged = building_construction_is_updatable() && type != BUILDING_DRAGGABLE_RESERVOIR;
    building_construction_clear_type();
    return dragged;
}

static int is_free(int x, int y, int size)
{
    return map_grid_is_inside(x, y, 1) && map_grid_is_inside(x + size - 1, y + size - 1, 1) &&
        map_tiles_are_clear(x, y, size, TERRAIN_NOT_CLEAR, 1);
}

// Whether a player would try to build this here
static int looks_possible(const build_case *c, building_type type, int x, int y)
{
    if (type == BUILDING_LOW_BRIDGE || type == BUILDING_SHIP_BRIDGE) {
        static grid_slice blocked;
        int length, direction;
        return map_bridge_calculate_length_direction(x, y, &length, &direction, &blocked) &&
            length >= (type == BUILDING_SHIP_BRIDGE ? 5 : 2);
    }
    int size = size_of(type);
    if (type == BUILDING_SHIPYARD || type == BUILDING_WHARF || type == BUILDING_DOCK) {
        return map_grid_is_inside(x, y, size) &&
            !map_water_determine_orientation(x, y, size, 0, 0, 0, 1, 0) &&
            (type != BUILDING_DOCK || building_dock_is_connected_to_open_water(x, y));
    }
    if (type == BUILDING_DRAGGABLE_RESERVOIR) {
        return is_free(x - 1, y - 1, 3);
    }
    if (type == BUILDING_HIPPODROME) {
        int vertical = c->rotation == 1 || c->rotation == 3;
        for (int part = 0; part < 3; part++) {
            if (!is_free(x + (vertical ? 0 : 5 * part), y + (vertical ? 5 * part : 0), 5)) {
                return 0;
            }
        }
        return 1;
    }
    if (building_is_military(type) && type != BUILDING_WALL && map_grid_is_inside(x, y, size) &&
        map_tiles_exists_outskirts(x, y, size)) {
        return 0;
    }
    if (is_dragged(type) && size < DRAG_TILES) {
        size = DRAG_TILES;
    }
    if (!is_free(x, y, size)) {
        return 0;
    }
    if (building_is_fort(type)) {
        static const int OFFSET_X[] = { 3, -1, -4, 0 };
        static const int OFFSET_Y[] = { -1, -4, 0, 3 };
        int ground_x = x + OFFSET_X[c->rotation];
        int ground_y = y + OFFSET_Y[c->rotation];
        if (!is_free(ground_x, ground_y, 4) || map_tiles_exists_outskirts(ground_x, ground_y, 4)) {
            return 0;
        }
    }
    building_construction_set_type(type, 0);
    int possible = building_construction_can_place_on_terrain(x, y, 0);
    building_construction_clear_type();
    return possible;
}

// What goes under needs the whole footprint of what follows
static int has_room(const build_case *c, int x, int y)
{
    int size = size_of(c->type);
    return is_free(x, y, size) &&
        !(building_is_military(c->type) && map_tiles_exists_outskirts(x, y, size));
}

// Finds somewhere for a part, other than where the earlier ones went
static int find_spot(const build_case *c, building_type type, int under)
{
    while (data.spot_index < data.num_spots) {
        int grid_offset = data.spots[data.spot_index++];
        int x = map_grid_offset_to_x(grid_offset);
        int y = map_grid_offset_to_y(grid_offset);
        if (under ? has_room(c, x, y) : looks_possible(c, type, x, y)) {
            data.x = x;
            data.y = y;
            return 1;
        }
    }
    return 0;
}

static void remember_map(void)
{
    for (int i = 0; i < data.num_spots; i++) {
        int grid_offset = data.spots[i];
        data.terrain_before[grid_offset] = map_terrain_get(grid_offset);
        data.building_before[grid_offset] = map_building_at(grid_offset);
        data.property_before[grid_offset] = map_property_is_plaza_earthquake_or_overgrown_garden(grid_offset);
    }
}

static building_construction_question question_for(int building_id, int grid_offset)
{
    if (building_id) {
        building *b = building_get(building_id);
        if (building_is_fort(b->type) || b->type == BUILDING_FORT_GROUND) {
            return BUILDING_CONSTRUCTION_ASK_DELETE_FORT;
        }
        if (building_monument_is_monument(b) && !building_monument_type_is_mini_monument(b->type)) {
            return BUILDING_CONSTRUCTION_ASK_DELETE_MONUMENT;
        }
    }
    return map_is_bridge(grid_offset) ? BUILDING_CONSTRUCTION_ASK_DELETE_BRIDGE : BUILDING_CONSTRUCTION_ASK_NOTHING;
}

// Notes what appeared around the spot since the map was remembered
static int find_built(built_area *area, building_type type, int *found_type)
{
    area->num_tiles = 0;
    area->question = BUILDING_CONSTRUCTION_ASK_NOTHING;
    area->x_min = area->y_min = GRID_SIZE;
    area->x_max = area->y_max = -1;
    *found_type = 0;
    // the city lives on until the answer comes, so something may have appeared nearby by itself
    int reach_of_spot = size_of(type) > DRAG_TILES ? size_of(type) : DRAG_TILES;
    int at_spot = 0;
    for (int y = data.y - REACH; y <= data.y + REACH; y++) {
        for (int x = data.x - REACH; x <= data.x + REACH; x++) {
            if (!map_grid_is_inside(x, y, 1)) {
                continue;
            }
            int grid_offset = map_grid_offset(x, y);
            int added = map_terrain_get(grid_offset) & ~data.terrain_before[grid_offset] & BUILT_TERRAIN;
            int building_id = map_building_at(grid_offset);
            int new_building = building_id && building_id != data.building_before[grid_offset];
            int new_plaza = map_property_is_plaza_earthquake_or_overgrown_garden(grid_offset) &&
                !data.property_before[grid_offset];
            if (!added && !new_building && !new_plaza) {
                continue;
            }
            // a fire of the city's own, which nobody can clear while it burns
            if (new_building && building_get(building_id)->type == BUILDING_BURNING_RUIN) {
                continue;
            }
            at_spot |= x >= data.x - 1 && x <= data.x + reach_of_spot &&
                y >= data.y - 1 && y <= data.y + reach_of_spot;
            if (new_building) {
                building *b = building_main(building_get(building_id));
                if (b->type == type || (type == BUILDING_DRAGGABLE_RESERVOIR && b->type == BUILDING_RESERVOIR)) {
                    *found_type = 1;
                }
            }
            building_construction_question question = question_for(new_building ? building_id : 0, grid_offset);
            if (question != BUILDING_CONSTRUCTION_ASK_NOTHING) {
                area->question = question;
            }
            area->tiles[area->num_tiles] = grid_offset;
            area->added[area->num_tiles] = added | (new_building ? TERRAIN_BUILDING : 0);
            area->num_tiles++;
            if (x < area->x_min) {
                area->x_min = x;
            }
            if (x > area->x_max) {
                area->x_max = x;
            }
            if (y < area->y_min) {
                area->y_min = y;
            }
            if (y > area->y_max) {
                area->y_max = y;
            }
        }
    }
    if (!at_spot && !*found_type) {
        area->num_tiles = 0;
    }
    // those that are terrain rather than buildings
    int terrain = type == BUILDING_ROAD || type == BUILDING_AQUEDUCT || type == BUILDING_WALL ||
        type == BUILDING_HIGHWAY || type == BUILDING_GARDENS || type == BUILDING_OVERGROWN_GARDENS ||
        type == BUILDING_PLAZA || type == BUILDING_LOW_BRIDGE || type == BUILDING_SHIP_BRIDGE;
    if (terrain && area->num_tiles) {
        *found_type = 1;
    }
    return area->num_tiles;
}

static int tiles_left(const built_area *area)
{
    int left = 0;
    for (int i = 0; i < area->num_tiles; i++) {
        left += (map_terrain_get(area->tiles[i]) & area->added[i]) != 0;
    }
    return left;
}

static void print_tiles_left(const built_area *area)
{
    for (int i = 0; i < area->num_tiles; i++) {
        int grid_offset = area->tiles[i];
        int left = map_terrain_get(grid_offset) & area->added[i];
        if (left) {
            int id = map_building_at(grid_offset);
            printf("BUILDS left at %d,%d: terrain 0x%x building %d\n", map_grid_offset_to_x(grid_offset),
                map_grid_offset_to_y(grid_offset), left, id ? building_get(id)->type : 0);
        }
    }
}

// A change of this threshold follows the command just issued; seeing it means that one was dealt with
static void ask_for_answer(void)
{
    data.marker = data.marker % 99 + 1;
    game_command_issue(GAME_COMMAND_SET_IMPORT_OVER, data.marker_resource, data.marker);
    data.asked_step = coop_step_count();
    data.waiting = 1;
}

static void issue_build(building_type type, int x_start, int y_start, int x_end, int y_end, int rotation,
    building_construction_question confirmed)
{
    int variants = building_variant_get_number_of_variants(type);
    building_construction_order order = {
        .type = type,
        .start_grid_offset = map_grid_offset(x_start, y_start),
        .end_grid_offset = map_grid_offset(x_end, y_end),
        .rotation = {
            .rotation = rotation,
            .variant = variants > 0 ? rotation % variants : 0,
            .road_orientation = 1 + rotation % 2
        },
        .confirmed = confirmed
    };
    game_command_issue_build(&order);
    ask_for_answer();
}

// Gives up on this attempt at a case; the last attempt counts as a failure
static int can_retry(void)
{
    data.stage = STAGE_DEMOLISHING;
    if (data.attempt + 1 < MAX_ATTEMPTS) {
        data.retrying = 1;
        return 1;
    }
    data.case_failed = 1;
    return 0;
}

static void build_part(void)
{
    const build_case *c = &data.cases[data.current];
    building_type type = data.part_type[data.part];
    int is_main = data.part == data.num_parts - 1;
    // what goes on top of the part just built stays on its spot; anything else looks for its own
    int under = !is_main && (c->need == NEEDS_ROAD_UNDER || c->need == NEEDS_WALL_UNDER);
    int on_top = is_main && (c->need == NEEDS_ROAD_UNDER || c->need == NEEDS_WALL_UNDER);
    if (!on_top) {
        if (!find_spot(c, type, under) || data.spots_tried >= MAX_SPOTS) {
            if (!can_retry()) {
                printf("BUILDS %s (%d) rotation %d: FAILED to place %s after %d spots\n", name_of(c->type),
                    c->type, c->rotation, name_of(type), data.spots_tried);
            }
            return;
        }
        data.spots_tried++;
    }
    // walls and roads go under the whole of what follows
    if (under) {
        int size = size_of(c->type);
        remember_map();
        if (c->type == BUILDING_PLAZA || c->type == BUILDING_ROADBLOCK) {
            issue_build(type, data.x, data.y, data.x, data.y, 0, BUILDING_CONSTRUCTION_ASK_NOTHING);
        } else if (c->need == NEEDS_ROAD_UNDER) {
            // a road through the middle, the way the arch or gate expects it
            if (c->rotation % 2) {
                issue_build(type, data.x, data.y + size / 2, data.x + size - 1, data.y + size / 2, 0,
                    BUILDING_CONSTRUCTION_ASK_NOTHING);
            } else {
                issue_build(type, data.x + size / 2, data.y, data.x + size / 2, data.y + size - 1, 0,
                    BUILDING_CONSTRUCTION_ASK_NOTHING);
            }
        } else {
            issue_build(type, data.x, data.y, data.x + size - 1, data.y, 0, BUILDING_CONSTRUCTION_ASK_NOTHING);
        }
        data.stage = STAGE_BUILDING;
        return;
    }
    remember_map();
    int x_end = data.x;
    int y_end = data.y;
    if (!on_top && is_dragged(type)) {
        x_end += DRAG_TILES - 1;
    }
    issue_build(type, data.x, data.y, x_end, y_end, is_main ? c->rotation : 0,
        BUILDING_CONSTRUCTION_ASK_NOTHING);
    data.stage = STAGE_BUILDING;
}

static void after_building(void)
{
    const build_case *c = &data.cases[data.current];
    building_type type = data.part_type[data.part];
    int is_main = data.part == data.num_parts - 1;
    int under = !is_main && (c->need == NEEDS_ROAD_UNDER || c->need == NEEDS_WALL_UNDER);
    int found_type;
    if (!find_built(&data.area[data.num_built], type, &found_type)) {
        if (c->type == BUILDING_REPAIR_LAND) {
            if (!can_retry()) {
                printf("BUILDS repair: FAILED at %d,%d\n", data.x, data.y);
            }
        } else if (is_main && (c->need == NEEDS_ROAD_UNDER || c->need == NEEDS_WALL_UNDER)) {
            if (!can_retry()) {
                printf("BUILDS %s (%d) rotation %d: FAILED, refused on top of %s at %d,%d\n", name_of(c->type),
                    c->type, c->rotation, name_of(data.part_type[0]), data.x, data.y);
            }
        } else {
            data.stage = STAGE_NEXT_PART; // somewhere else, then
        }
        return;
    }
    data.num_built++;
    if (!found_type) {
        // take it down; it only counts if it keeps happening
        if (!can_retry()) {
            printf("BUILDS %s (%d) rotation %d: FAILED, %s at %d,%d built something else\n", name_of(c->type),
                c->type, c->rotation, name_of(type), data.x, data.y);
        }
        return;
    }
    if (!is_main && !data.case_failed) {
        data.part++;
        data.spots_tried = 0;
        // the thing on top starts from the same spot
        if (!under) {
            data.spot_index = 0;
        }
        data.stage = STAGE_NEXT_PART;
        return;
    }
    data.stage = STAGE_DEMOLISHING;
}

// Takes down the latest thing built, until none are left
static void demolish(void)
{
    if (!data.num_built) {
        const build_case *c = &data.cases[data.current];
        if (data.retrying && !data.case_failed) {
            data.attempt++;
            data.stage = STAGE_NEXT_CASE;
            return;
        }
        if (data.case_failed) {
            data.failed++;
        } else {
            printf("BUILDS %s (%d) rotation %d%s: ok\n", name_of(c->type), c->type, c->rotation,
                c->need == NEEDS_ROAD_UNDER ? " on a road" : c->need == NEEDS_WALL_UNDER ? " on a wall" : "");
            data.placed++;
        }
        fflush(stdout);
        data.stage = STAGE_NEXT_CASE;
        return;
    }
    built_area *area = &data.area[data.num_built - 1];
    // what was on top may have taken what was under it along
    if (!tiles_left(area)) {
        data.num_built--;
        data.demolish_tries = 0;
        return;
    }
    int max_tries = area->question == BUILDING_CONSTRUCTION_ASK_DELETE_BRIDGE ?
        MAX_BRIDGE_DEMOLISH_TRIES : MAX_DEMOLISH_TRIES;
    if (data.demolish_tries >= max_tries) {
        const build_case *c = &data.cases[data.current];
        print_tiles_left(area);
        if (!can_retry()) {
            printf("BUILDS %s (%d) rotation %d: FAILED to demolish %d tiles in %d,%d to %d,%d (question %d)\n",
                name_of(c->type), c->type, c->rotation, tiles_left(area), area->x_min, area->y_min, area->x_max,
                area->y_max, area->question);
        }
        data.num_built--;
        data.demolish_tries = 0;
        return;
    }
    data.demolish_tries++;
    issue_build(BUILDING_CLEAR_LAND, area->x_min, area->y_min, area->x_max, area->y_max, 0, area->question);
}

static int city_has(building_type type)
{
    for (building *b = building_first_of_type(type); b; b = b->next_of_type) {
        if (b->state == BUILDING_STATE_IN_USE || b->state == BUILDING_STATE_CREATED ||
            b->state == BUILDING_STATE_MOTHBALLED) {
            return 1;
        }
    }
    return 0;
}

// Whether the rules refuse a second one
static int only_one_allowed(building_type type)
{
    switch (type) {
        case BUILDING_SENATE:
        case BUILDING_CITY_MINT:
        case BUILDING_HIGHWAY_STATION:
        case BUILDING_MESS_HALL:
        case BUILDING_LIGHTHOUSE:
        case BUILDING_CARAVANSERAI:
        case BUILDING_COLOSSEUM:
        case BUILDING_HIPPODROME:
            return 1;
        case BUILDING_BARRACKS:
            return !config_get(CONFIG_GP_CH_MULTIPLE_BARRACKS);
        default:
            return building_monument_type_is_monument(type) && !building_monument_type_is_mini_monument(type);
    }
}

static void start_case(void)
{
    const build_case *c = &data.cases[data.current];
    if (only_one_allowed(c->type) && city_has(c->type)) {
        printf("BUILDS %s (%d) rotation %d: skipped, the city has the only one allowed\n", name_of(c->type),
            c->type, c->rotation);
        data.had_one++;
        data.stage = STAGE_NEXT_CASE;
        return;
    }
    data.num_parts = 0;
    if (c->need == NEEDS_ROAD_UNDER) {
        data.part_type[data.num_parts++] = BUILDING_ROAD;
    } else if (c->need == NEEDS_WALL_UNDER) {
        data.part_type[data.num_parts++] = BUILDING_WALL;
    } else if (c->need == NEEDS_BUILDING && !city_has(c->needed)) {
        data.part_type[data.num_parts++] = c->needed;
    }
    data.part_type[data.num_parts++] = c->type;
    data.part = 0;
    data.num_built = 0;
    // another attempt goes on to spots not tried yet
    if (!data.retrying) {
        data.spot_index = 0;
    }
    data.retrying = 0;
    data.spots_tried = 0;
    data.demolish_tries = 0;
    data.case_failed = 0;
    data.stage = STAGE_NEXT_PART;
}

static int is_ruin_to_repair(int grid_offset)
{
    unsigned int id = map_building_rubble_building_id(grid_offset);
    return id && map_terrain_is(grid_offset, TERRAIN_RUBBLE) && building_get(id)->type == BUILDING_PREFECTURE &&
        building_can_repair(building_get(id));
}

// The ruin the host left behind is repaired, and then cleared away like anything else. The city may
// have ruins of its own that cannot be repaired just then, so another attempt takes the next one.
static void repair_ruin(void)
{
    int num_ruins = 0;
    for (int i = 0; i < data.num_spots; i++) {
        num_ruins += is_ruin_to_repair(data.spots[i]);
    }
    int skip = num_ruins ? data.attempt % num_ruins : 0;
    for (int i = 0; i < data.num_spots; i++) {
        int grid_offset = data.spots[i];
        if (is_ruin_to_repair(grid_offset) && !skip--) {
            data.x = map_grid_offset_to_x(grid_offset);
            data.y = map_grid_offset_to_y(grid_offset);
            data.part_type[0] = BUILDING_PREFECTURE;
            data.num_parts = 1;
            data.part = 0;
            remember_map();
            issue_build(BUILDING_REPAIR_LAND, data.x, data.y, data.x, data.y, 0, BUILDING_CONSTRUCTION_ASK_REPAIR);
            data.stage = STAGE_BUILDING;
            return;
        }
    }
    printf("BUILDS repair: FAILED, no ruin found\n");
    data.failed++;
    data.stage = STAGE_NEXT_CASE;
}

int game_headless_coop_builds_frame(void)
{
    if (data.stage == STAGE_DONE) {
        return 1;
    }
    if (!data.num_spots) {
        list_spots();
        list_cases();
        data.current = -1;
        data.marker_resource = RESOURCE_WHEAT;
        data.marker = city_resource_import_over(data.marker_resource);
        printf("BUILDS %d cases\n", data.num_cases);
    }
    if (data.waiting) {
        if (city_resource_import_over(data.marker_resource) != data.marker) {
            // a city sent again starts counting afresh
            if (coop_step_count() < data.asked_step) {
                data.asked_step = coop_step_count();
            }
            if (coop_step_count() - data.asked_step > ANSWER_LIMIT_STEPS) {
                const build_case *c = &data.cases[data.current < data.num_cases ? data.current : 0];
                printf("BUILDS no answer from the host, giving up on %s (%d) rotation %d: "
                    "asked at step %u, nothing by step %u\n", name_of(c->type), c->type, c->rotation,
                    data.asked_step, coop_step_count());
                data.failed++;
                data.stage = STAGE_DONE;
                return 1;
            }
            return 0;
        }
        data.waiting = 0;
        if (data.stage == STAGE_BUILDING) {
            after_building();
        }
        return 0;
    }
    switch (data.stage) {
        case STAGE_NEXT_CASE:
            if (!data.retrying) {
                data.current++;
                data.attempt = 0;
            }
            if (data.current >= data.num_cases) {
                data.stage = STAGE_SETTLING;
            } else if (data.cases[data.current].type == BUILDING_REPAIR_LAND) {
                data.num_built = 0;
                data.retrying = 0;
                data.case_failed = 0;
                data.demolish_tries = 0;
                repair_ruin();
            } else {
                start_case();
            }
            break;
        case STAGE_NEXT_PART:
            build_part();
            break;
        case STAGE_DEMOLISHING:
            demolish();
            break;
        case STAGE_SETTLING:
            // long enough for the cities to be compared once more
            if (++data.settle_frames > SETTLE_STEPS) {
                data.stage = STAGE_DONE;
            }
            break;
        default:
            break;
    }
    return data.stage == STAGE_DONE;
}

int game_headless_coop_builds_report(void)
{
    printf("BUILDS %d of %d cases placed and demolished, %d failed, %d skipped, "
        "%d types not offered%s\n", data.placed, data.num_cases, data.failed, data.had_one, data.not_offered,
        data.stage == STAGE_DONE ? "" : ", NOT FINISHED");
    return data.stage == STAGE_DONE && !data.failed ? 0 : 1;
}
