#include "shared_undo.h"

#include "building/building.h"
#include "building/construction.h"
#include "building/construction_building.h"
#include "building/construction_clear.h"
#include "building/properties.h"
#include "building/storage.h"
#include "city/population.h"
#include "city/view.h"
#include "core/config.h"
#include "figure/figure.h"
#include "game/orientation.h"
#include "game/undo_step.h"
#include "graphics/window.h"
#include "map/grid.h"
#include "map/natives.h"
#include "map/property.h"
#include "map/tile_values.h"
#include "scenario/earthquake.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    int grid_offset;
    map_tile_values before;
    map_tile_values after;
    int looks_only; // the same stands on it as before, only drawn or marked differently
} tile_change;

// How far from a changed tile something else can make the ground look different
#define SURROUNDINGS_MARGIN 4

// What the build did to one of the step's buildings, as far as the step does not say
typedef struct {
    int instances_added; // of a building that all of its kind share
    int slot_was_freed; // the building was demolished
    int storage_was_freed; // and the storage it had
    int homeless_people; // who left it and can move back, or 0
} building_change;

static struct {
    int available;
    undo_step step;
    int orientation; // the side this machine looked from, which what is kept of the map is drawn for
    int ages[POPULATION_AGES]; // of the people who left demolished houses
    building_change buildings[UNDO_MAX_BUILDINGS];
    building_type changed_types[UNDO_MAX_TYPE_CHANGES]; // what the step's type changes made of each
    tile_change *tiles; // where something else stands than before
    int num_tiles;
    int max_tiles;
    int num_changed_tiles; // those where something else stands than before
    int x_min, y_min, x_max, y_max; // around them
    uint32_t surroundings; // what stood there and nearby once the build was done
} records[SHARED_UNDO_MAX_PLAYERS];

static int is_player(int player)
{
    return player >= 0 && player < SHARED_UNDO_MAX_PLAYERS;
}

// Everything that the record kept for itself can be taken by others again
static void forget(int player)
{
    if (!records[player].available) {
        return;
    }
    records[player].available = 0;
    building_trim();
    building_storage_trim();
}

void game_shared_undo_clear(void)
{
    for (int i = 0; i < SHARED_UNDO_MAX_PLAYERS; i++) {
        forget(i);
    }
}

int game_shared_undo_is_available(int player)
{
    return is_player(player) && records[player].available;
}

static int has_storage(building_type type)
{
    return type == BUILDING_WAREHOUSE || type == BUILDING_GRANARY;
}

static int is_storage_free(const building *b)
{
    return !building_storage_get_array_entry(b->storage_id)->in_use;
}

// The people who left a demolished house, while they are still on their way
static int homeless_people_of(const building *house)
{
    if (!building_is_house(house->type) || !house->figure_id) {
        return 0;
    }
    const figure *f = figure_get(house->figure_id);
    return f->state == FIGURE_STATE_ALIVE && f->type == FIGURE_HOMELESS && f->building_id == house->id ?
        f->migrant_num_people : 0;
}

static int add_tile(int player, const tile_change *change)
{
    if (records[player].num_tiles == records[player].max_tiles) {
        int max_tiles = records[player].max_tiles ? records[player].max_tiles * 2 : 64;
        tile_change *tiles = realloc(records[player].tiles, max_tiles * sizeof(tile_change));
        if (!tiles) {
            return 0;
        }
        records[player].tiles = tiles;
        records[player].max_tiles = max_tiles;
    }
    records[player].tiles[records[player].num_tiles++] = *change;
    return 1;
}

static uint32_t hash_surroundings(int player)
{
    int x_min = records[player].x_min - SURROUNDINGS_MARGIN;
    int y_min = records[player].y_min - SURROUNDINGS_MARGIN;
    int x_max = records[player].x_max + SURROUNDINGS_MARGIN;
    int y_max = records[player].y_max + SURROUNDINGS_MARGIN;
    map_grid_bound_area(&x_min, &y_min, &x_max, &y_max);
    uint32_t hash = 2166136261u;
    for (int y = y_min; y <= y_max; y++) {
        for (int x = x_min; x <= x_max; x++) {
            map_tile_values values;
            map_tile_values_get(map_grid_offset(x, y), 0, &values);
            hash = map_tile_values_add_to_hash(hash, &values);
        }
    }
    return hash;
}

static void add_to_area(int player, int grid_offset)
{
    int x = map_grid_offset_to_x(grid_offset);
    int y = map_grid_offset_to_y(grid_offset);
    if (!records[player].num_changed_tiles++) {
        records[player].x_min = records[player].x_max = x;
        records[player].y_min = records[player].y_max = y;
        return;
    }
    records[player].x_min = x < records[player].x_min ? x : records[player].x_min;
    records[player].y_min = y < records[player].y_min ? y : records[player].y_min;
    records[player].x_max = x > records[player].x_max ? x : records[player].x_max;
    records[player].y_max = y > records[player].y_max ? y : records[player].y_max;
}

// Compares the map with what was kept of it before the build
static int record_tiles(int player)
{
    records[player].num_tiles = 0;
    records[player].num_changed_tiles = 0;
    for (int grid_offset = 0; grid_offset < GRID_SIZE * GRID_SIZE; grid_offset++) {
        tile_change change = { grid_offset };
        map_tile_values_get(grid_offset, 1, &change.before);
        map_tile_values_get(grid_offset, 0, &change.after);
        if (map_tile_values_are_equal(&change.before, &change.after)) {
            continue;
        }
        change.looks_only = map_tile_values_hold_the_same(&change.before, &change.after);
        if (!add_tile(player, &change)) {
            return 0;
        }
        if (!change.looks_only) {
            add_to_area(player, grid_offset);
        }
    }
    if (records[player].num_changed_tiles) {
        records[player].surroundings = hash_surroundings(player);
    }
    return 1;
}

void game_shared_undo_record(int player)
{
    if (!is_player(player)) {
        return;
    }
    forget(player);
    const undo_step *step = game_undo_step_of_last_build();
    if (!step || !config_get(CONFIG_COOP_OWN_UNDO) || !record_tiles(player)) {
        return;
    }
    records[player].step = *step;
    records[player].orientation = city_view_orientation();
    city_population_get_undo(records[player].ages);
    for (int i = 0; i < UNDO_MAX_BUILDINGS; i++) {
        const building *copy = &step->buildings[i];
        building_change *change = &records[player].buildings[i];
        memset(change, 0, sizeof(building_change));
        if (!copy->id) {
            continue;
        }
        // nothing else may take the slot, even where the build left it at the end of the list
        building_keep_slot(copy->id);
        const building *b = building_get(copy->id);
        if (building_properties_for_type(copy->type)->shared) {
            change->instances_added = b->subtype.instances - copy->subtype.instances;
        } else if (step->type == BUILDING_CLEAR_LAND) {
            change->slot_was_freed = b->state == BUILDING_STATE_UNUSED;
            change->storage_was_freed = has_storage(copy->type) && is_storage_free(copy);
            if (change->storage_was_freed) {
                building_storage_keep_slot(copy->storage_id);
            }
            change->homeless_people = homeless_people_of(copy);
        }
    }
    for (int i = 0; i < step->type_changes.num; i++) {
        records[player].changed_types[i] = building_get(step->type_changes.items[i].building_id)->type;
    }
    records[player].available = 1;
}

// Whether the building can still be what a tile of rubble names
static int is_ruin(const building *b)
{
    if (b->state == BUILDING_STATE_RUBBLE) {
        return 1;
    }
    // A burning ruin that was repaired keeps its type. The one record that stands for every wall or
    // aqueduct is named by their rubble while the others stand.
    return (b->type == BUILDING_BURNING_RUIN || building_properties_for_type(b->type)->shared) &&
        (b->state == BUILDING_STATE_IN_USE || b->state == BUILDING_STATE_CREATED ||
        b->state == BUILDING_STATE_MOTHBALLED);
}

// Whether the city is still as the build left it, wherever taking it back would change something
static int can_take_back(int player)
{
    const undo_step *step = &records[player].step;
    for (int i = 0; i < records[player].num_tiles; i++) {
        const tile_change *change = &records[player].tiles[i];
        map_tile_values now;
        map_tile_values_get(change->grid_offset, 0, &now);
        // Rubble must not come back naming a building that is no ruin any more, such as one that the
        // other player repaired: clearing it again would destroy whatever took its number.
        // Where only the looks changed, the name goes back only if nobody has changed it since.
        int name_goes_back = !change->looks_only || now.rubble == change->after.rubble;
        if (name_goes_back && change->before.rubble && change->before.rubble != now.rubble &&
            !is_ruin(building_get(change->before.rubble))) {
            return 0;
        }
        if (!change->looks_only && !map_tile_values_hold_the_same(&change->after, &now)) {
            return 0;
        }
    }
    if (game_undo_step_is_outdated(step)) {
        return 0;
    }
    // a gate made of a wall can go without any tile showing it
    for (int i = 0; i < step->type_changes.num; i++) {
        const building *b = building_get(step->type_changes.items[i].building_id);
        if (b->state != BUILDING_STATE_IN_USE || b->type != records[player].changed_types[i]) {
            return 0;
        }
    }
    for (int i = 0; i < UNDO_MAX_BUILDINGS; i++) {
        const building *copy = &step->buildings[i];
        const building_change *change = &records[player].buildings[i];
        if (!copy->id || step->type != BUILDING_CLEAR_LAND || building_properties_for_type(copy->type)->shared) {
            continue;
        }
        if ((change->slot_was_freed && building_get(copy->id)->state != BUILDING_STATE_UNUSED) ||
            (change->storage_was_freed && !is_storage_free(copy)) ||
            (change->homeless_people && homeless_people_of(copy) != change->homeless_people) ||
            building_construction_has_the_only_one(copy->type)) {
            return 0;
        }
    }
    return 1;
}

// Redraws the ground around what was taken back, as demolishing does
static void redraw_ground(int player)
{
    int x_min = records[player].x_min;
    int y_min = records[player].y_min;
    int x_max = records[player].x_max;
    int y_max = records[player].y_max;
    // buildings are not settled here as demolishing does: a lone player's undo does not either
    building_construction_clear_update_ground(x_min, y_min, x_max, y_max, 1);
    building_construction_clear_update_walls(x_min, y_min, x_max, y_max, 1);
    // redrawing gardens drops the mark of native land
    map_natives_check_land(0);
}

// Gives the step what it needs of the map as it was before the build, and only that
static void keep_tiles_as_before(int player)
{
    // as far as the step can tell, the map was like this before, except where its build changed it
    game_undo_step_backup_map();
    for (int i = 0; i < records[player].num_tiles; i++) {
        const tile_change *change = &records[player].tiles[i];
        if (!change->looks_only) {
            map_tile_values_set_backup(change->grid_offset, &change->before);
            continue;
        }
        map_tile_values now;
        map_tile_values_get(change->grid_offset, 0, &now);
        if (map_tile_values_hold_the_same(&change->after, &now)) {
            map_tile_values_take_back_looks(&change->before, &change->after, &now);
            map_tile_values_set_backup(change->grid_offset, &now);
        }
    }
}

static void take_back(int player)
{
    static undo_step step;
    step = records[player].step;
    // pictures, bridges among them, go back as they were drawn: for the side looked from then
    int orientation = city_view_orientation();
    if (city_view_is_own()) {
        game_orientation_face(records[player].orientation);
    }
    // A lone player's undo leaves the ground exactly as it was. Where others have changed something
    // nearby since, it has to be redrawn to fit.
    int changed_nearby = records[player].num_changed_tiles &&
        hash_surroundings(player) != records[player].surroundings;
    for (int i = 0; i < UNDO_MAX_BUILDINGS; i++) {
        building *copy = &step.buildings[i];
        if (copy->id && building_properties_for_type(copy->type)->shared) {
            // others may have added to it or taken from it since
            int instances = building_get(copy->id)->subtype.instances - records[player].buildings[i].instances_added;
            copy->subtype.instances = instances > 0 ? instances : 0;
        }
    }
    city_population_set_undo(records[player].ages);
    keep_tiles_as_before(player);
    game_undo_step_apply(&step);
    if (changed_nearby) {
        redraw_ground(player);
    }
    map_property_clear_constructing_and_deleted();
    if (city_view_is_own()) {
        game_orientation_face(orientation);
    }
}

int game_shared_undo_perform(int player)
{
    if (!game_shared_undo_is_available(player)) {
        return 0;
    }
    int possible = !scenario_earthquake_is_in_progress() && can_take_back(player);
    // forgotten first, so that what the build added gives up its slots again, as for a lone player
    forget(player);
    if (possible) {
        take_back(player);
    }
    window_invalidate();
    return possible;
}

void game_shared_undo_reduce_time_available(void)
{
    for (int i = 0; i < SHARED_UNDO_MAX_PLAYERS; i++) {
        if (!records[i].available) {
            continue;
        }
        if (records[i].step.timeout_ticks <= 0 || scenario_earthquake_is_in_progress()) {
            forget(i);
            window_invalidate();
            continue;
        }
        records[i].step.timeout_ticks--;
        if (game_undo_step_is_outdated(&records[i].step)) {
            forget(i);
            window_invalidate();
        }
    }
}

void game_shared_undo_forget_rubble(unsigned int building_id)
{
    for (int player = 0; player < SHARED_UNDO_MAX_PLAYERS; player++) {
        if (!records[player].available) {
            continue;
        }
        for (int i = 0; i < records[player].num_tiles; i++) {
            if (records[player].tiles[i].before.rubble == building_id) {
                records[player].tiles[i].before.rubble = 0;
            }
        }
    }
}

int game_shared_undo_holds_storage(int storage_id)
{
    for (int player = 0; player < SHARED_UNDO_MAX_PLAYERS; player++) {
        if (!records[player].available) {
            continue;
        }
        for (int i = 0; i < UNDO_MAX_BUILDINGS; i++) {
            if (records[player].buildings[i].storage_was_freed &&
                records[player].step.buildings[i].storage_id == storage_id) {
                return 1;
            }
        }
    }
    return 0;
}

int game_shared_undo_contains_building(int building_id)
{
    if (building_id <= 0) {
        return 0;
    }
    for (int player = 0; player < SHARED_UNDO_MAX_PLAYERS; player++) {
        if (!records[player].available) {
            continue;
        }
        for (int i = 0; i < UNDO_MAX_BUILDINGS; i++) {
            if (records[player].step.buildings[i].id == (unsigned int) building_id) {
                return 1;
            }
        }
    }
    return 0;
}
