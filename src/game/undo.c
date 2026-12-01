#include "undo.h"

#include "building/connectable.h"
#include "building/construction.h"
#include "building/house.h"
#include "building/image.h"
#include "building/industry.h"
#include "building/menu.h"
#include "building/monument.h"
#include "building/properties.h"
#include "building/storage.h"
#include "building/warehouse.h"
#include "building/storage.h"
#include "city/buildings.h"
#include "city/finance.h"
#include "city/population.h"
#include "core/calc.h"
#include "core/image.h"
#include "figure/roamer_preview.h"
#include "game/resource.h"
#include "game/shared_undo.h"
#include "game/undo_step.h"
#include "graphics/window.h"
#include "map/aqueduct.h"
#include "map/building.h"
#include "map/building_tiles.h"
#include "map/grid.h"
#include "map/image.h"
#include "map/property.h"
#include "map/routing_terrain.h"
#include "map/sprite.h"
#include "map/terrain.h"
#include "map/tiles.h"
#include "map/tile_values.h"
#include "scenario/earthquake.h"

#include <string.h>

static struct {
    int disallowed;
    int available;
    int ready;
    undo_step step;
} data;

static unsigned int times_disabled; // only ever compared, so never reset or saved

int game_can_undo(void)
{
    return !data.disallowed && data.ready && data.available;
}

void game_undo_set_allowed(int allowed)
{
    data.disallowed = !allowed;
    data.available = 0;
}

void game_undo_disable(void)
{
    data.available = 0;
    times_disabled++;
}

unsigned int game_undo_times_disabled(void)
{
    return times_disabled;
}

void game_undo_forget_rubble(unsigned int building_id)
{
    map_building_forget_kept_rubble(building_id);
    game_shared_undo_forget_rubble(building_id);
}

void game_undo_add_building(building *b)
{
    if (b->id <= 0) {
        return;
    }
    data.step.num_buildings = 0;
    int is_on_list = 0;
    for (int i = 0; i < UNDO_MAX_BUILDINGS; i++) {
        if (data.step.buildings[i].id) {
            data.step.num_buildings++;
        }
        if (data.step.buildings[i].id == b->id) {
            is_on_list = 1;
        }
    }
    if (!is_on_list) {
        for (int i = 0; i < UNDO_MAX_BUILDINGS; i++) {
            if (!data.step.buildings[i].id) {
                data.step.num_buildings++;
                memcpy(&data.step.buildings[i], b, sizeof(building));
                return;
            }
        }
        data.available = 0;
    }
}

void game_undo_adjust_building(building *b)
{
    for (int i = 0; i < UNDO_MAX_BUILDINGS; i++) {
        if (data.step.buildings[i].id == b->id) {
            // found! update the building now
            memcpy(&data.step.buildings[i], b, sizeof(building));
        }
    }
}

int game_undo_contains_building(int building_id)
{
    if (building_id <= 0 || !game_can_undo()) {
        return 0;
    }
    if (data.step.num_buildings <= 0) {
        return 0;
    }
    for (int i = 0; i < UNDO_MAX_BUILDINGS; i++) {
        if (data.step.buildings[i].id == (unsigned int) building_id) {
            return 1;
        }
    }
    return 0;
}

static void clear_buildings(void)
{
    data.step.num_buildings = 0;
    memset(data.step.buildings, 0, UNDO_MAX_BUILDINGS * sizeof(building));
    data.step.type_changes.num = 0;
    city_population_reset_undo();
}

void game_undo_record_building_type(building *b)
{
    if (!b || b->id <= 0 || data.step.type_changes.num >= UNDO_MAX_TYPE_CHANGES) {
        return;
    }
    // Only record the first snapshot (before any change this build action)
    for (int i = 0; i < data.step.type_changes.num; i++) {
        if (data.step.type_changes.items[i].building_id == b->id) {
            return;
        }
    }
    data.step.type_changes.items[data.step.type_changes.num].building_id = b->id;
    data.step.type_changes.items[data.step.type_changes.num].original_type = b->type;
    data.step.type_changes.num++;
}

void game_undo_restore_building_types(void)
{
    for (int i = 0; i < data.step.type_changes.num; i++) {
        building *b = building_get(data.step.type_changes.items[i].building_id);
        if (b && b->id > 0) {
            building_change_type(b, data.step.type_changes.items[i].original_type);
        }
    }
    data.step.type_changes.num = 0;
}

int game_undo_start_build(building_type type)
{
    data.ready = 0;
    data.available = 1;
    data.step.timeout_ticks = 0;
    data.step.building_cost = 0;
    data.step.type = type;
    clear_buildings();
    for (int i = 1; i < building_count(); i++) {
        building *b = building_get(i);
        if (b->state == BUILDING_STATE_UNDO) {
            data.available = 0;
            return 0;
        }
        if (b->state == BUILDING_STATE_DELETED_BY_PLAYER) {
            data.available = 0;
        }
    }

    game_undo_step_backup_map();

    return 1;
}

void game_undo_step_backup_map(void)
{
    map_image_backup();
    map_terrain_backup();
    map_aqueduct_backup();
    map_property_backup();
    map_sprite_backup();
    map_building_backup();
}

void game_undo_restore_building_state(void)
{
    for (int i = 0; i < data.step.num_buildings; i++) {
        if (data.step.buildings[i].id) {
            building *b = building_get(data.step.buildings[i].id);
            if (b->state == BUILDING_STATE_DELETED_BY_PLAYER) {
                b->state = BUILDING_STATE_IN_USE;
            }
            b->is_deleted = 0;
        }
    }
    clear_buildings();
}

static void restore_map_images(void)
{
    int map_width, map_height;
    map_grid_size(&map_width, &map_height);
    for (int y = 0; y < map_height; y++) {
        for (int x = 0; x < map_width; x++) {
            int grid_offset = map_grid_offset(x, y);
            if (!map_building_at(grid_offset) || map_terrain_is(grid_offset, TERRAIN_AQUEDUCT)) {
                map_image_restore_at(grid_offset);
            }
        }
    }
}

void game_undo_restore_map(int include_properties)
{
    map_terrain_restore();
    map_aqueduct_restore();
    map_building_restore();
    if (include_properties) {
        map_property_restore();
    }
    restore_map_images();
}

void game_undo_finish_build(int cost)
{
    data.ready = 1;
    data.step.timeout_ticks = 500;
    data.step.building_cost = cost;
    window_invalidate();
}

static void add_building_to_terrain(building *b)
{
    if (b->id <= 0) {
        return;
    }
    if (building_is_farm(b->type)) {
        map_building_tiles_add_farm(b->id, b->x, b->y, building_image_get_base_farm_crop(b->type),
            calc_percentage(b->data.industry.progress, building_industry_get_max_progress(b)));
    } else {
        int size = building_properties_for_type(b->type)->size;
        if (building_is_house(b->type) && b->house_is_merged) {
            size = 2;
        }
        map_building_tiles_add(b->id, b->x, b->y, size, 0, 0);
        if (b->type == BUILDING_WHARF) {
            b->data.industry.fishing_boat_id = 0;
        }
    }
    b->state = BUILDING_STATE_IN_USE;
}

// Gatehouses, towers, warehouses and others can be built over a road or a wall, which goes when they
// are taken away again. @return 1 if any of that was brought back
static int restore_covered_tiles(const building *b)
{
    int restored = 0;
    for (int y = b->y; y < b->y + b->size; y++) {
        for (int x = b->x; x < b->x + b->size; x++) {
            int grid_offset = map_grid_offset(x, y);
            map_tile_values kept;
            map_tile_values_get(grid_offset, 1, &kept);
            int covered = kept.terrain & (TERRAIN_ROAD | TERRAIN_WALL);
            if (!covered || map_building_at(grid_offset) ||
                (kept.building && !building_properties_for_type(building_get(kept.building)->type)->shared)) {
                continue;
            }
            map_terrain_add(grid_offset, covered);
            if (kept.building) {
                map_building_set(grid_offset, kept.building);
                map_terrain_add(grid_offset, TERRAIN_BUILDING);
            }
            if (map_property_covering_of(kept.bitfields)) {
                map_property_mark_plaza_earthquake_or_overgrown_garden(grid_offset);
            }
            map_image_restore_at(grid_offset);
            restored = 1;
        }
    }
    return restored;
}

static void perform_step(void)
{
    city_finance_process_construction(-data.step.building_cost);
    if (data.step.type == BUILDING_CLEAR_LAND) {
        for (int i = 0; i < data.step.num_buildings; i++) {
            if (data.step.buildings[i].id) {
                if (building_properties_for_type(data.step.buildings[i].type)->shared) {
                    building *original = building_get(data.step.buildings[i].id);
                    original->subtype.instances = data.step.buildings[i].subtype.instances;
                    continue;
                }
                building *b = building_restore_from_undo(&data.step.buildings[i]);
                switch (b->type) {
                    default:
                        break;
                    case BUILDING_WAREHOUSE:
                    case BUILDING_GRANARY:
                        if (!building_storage_restore(b->storage_id)) {
                            building_storage_reset_building_ids();
                        }
                        break;
                    case BUILDING_TRIUMPHAL_ARCH:
                        city_buildings_build_triumphal_arch();
                        building_menu_update();
                        if (building_construction_type() == BUILDING_TRIUMPHAL_ARCH &&
                            !building_menu_is_enabled(BUILDING_TRIUMPHAL_ARCH)) {
                            building_construction_clear_type();
                        }
                        break;
                }
                if (building_is_house(b->type)) {
                    building_house_restore_population_after_undo(b);
                }
                add_building_to_terrain(b);
            }
        }
        map_terrain_restore();
        map_aqueduct_restore();
        map_sprite_restore();
        map_image_restore();
        map_property_restore();
        map_building_restore();
        map_property_clear_constructing_and_deleted();
    } else {
        int restore_map_buildings = 0;
        for (int i = 0; i < data.step.num_buildings; i++) {
            if (data.step.buildings[i].id && building_properties_for_type(data.step.buildings[i].type)->shared) {
                building *original = building_get(data.step.buildings[i].id);
                original->subtype.instances = data.step.buildings[i].subtype.instances;
                restore_map_buildings = 1;
            }
        }
        if (restore_map_buildings) {
            map_building_restore();
        }
        if (data.step.type == BUILDING_AQUEDUCT || data.step.type == BUILDING_ROAD ||
            data.step.type == BUILDING_WALL || data.step.type == BUILDING_HIGHWAY) {
            map_terrain_restore();
            map_aqueduct_restore();
            restore_map_images();
            game_undo_restore_building_types();
            building_connectable_update_connections();
        } else if (data.step.type == BUILDING_LOW_BRIDGE || data.step.type == BUILDING_SHIP_BRIDGE) {
            map_terrain_restore();
            map_building_restore();
            map_sprite_restore();
            restore_map_images();
            // boats would otherwise go on treating the tiles as a bridge
            map_routing_update_water();
        } else if (data.step.type == BUILDING_PLAZA || data.step.type == BUILDING_GARDENS ||
            data.step.type == BUILDING_OVERGROWN_GARDENS) {
            map_terrain_restore();
            map_aqueduct_restore();
            map_property_restore();
            restore_map_images();
        } else if (data.step.num_buildings) {
            if (data.step.type == BUILDING_DRAGGABLE_RESERVOIR) {
                map_terrain_restore();
                map_aqueduct_restore();
                restore_map_images();
            }
            for (int i = 0; i < data.step.num_buildings; i++) {
                if (data.step.buildings[i].id && !building_properties_for_type(data.step.buildings[i].type)->shared) {
                    building_get(data.step.buildings[i].id)->state = BUILDING_STATE_UNDO;
                }
            }
            building_update_state();
            int restored = 0;
            for (int i = 0; i < data.step.num_buildings; i++) {
                const building *b = &data.step.buildings[i];
                if (b->id && !building_properties_for_type(b->type)->shared) {
                    restored |= restore_covered_tiles(b);
                }
            }
            if (restored) {
                // the ground around was drawn as if there was nothing there
                map_tiles_update_all_walls();
                map_tiles_update_all_roads();
                map_tiles_update_all_highways();
                map_tiles_update_all_plazas();
            }
        }
    }
    map_routing_update_land();
    map_routing_update_walls();
    figure_roamer_preview_reset(building_construction_type());
    data.step.num_buildings = 0;
}

void game_undo_perform(void)
{
    if (!game_can_undo()) {
        return;
    }
    data.available = 0;
    perform_step();
}

const undo_step *game_undo_step_of_last_build(void)
{
    return data.ready && data.available ? &data.step : 0;
}

void game_undo_step_apply(const undo_step *step)
{
    data.available = 0;
    data.step = *step;
    perform_step();
}

int game_undo_step_is_outdated(const undo_step *step)
{
    switch (step->type) {
        case BUILDING_CLEAR_LAND:
        case BUILDING_AQUEDUCT:
        case BUILDING_ROAD:
        case BUILDING_HIGHWAY:
        case BUILDING_WALL:
        case BUILDING_LOW_BRIDGE:
        case BUILDING_SHIP_BRIDGE:
        case BUILDING_PLAZA:
        case BUILDING_GARDENS:
        case BUILDING_OVERGROWN_GARDENS:
            return 0;
        default: break;
    }
    if (step->num_buildings <= 0) {
        return 1;
    }
    if (step->type == BUILDING_HOUSE_VACANT_LOT) {
        for (int i = 0; i < step->num_buildings; i++) {
            if (step->buildings[i].id && building_get(step->buildings[i].id)->house_population) {
                // no undo on a new house where people moved in
                return 1;
            }
        }
    }
    for (int i = 0; i < step->num_buildings; i++) {
        if (step->buildings[i].id) {
            building *b = building_get(step->buildings[i].id);
            if (b->state == BUILDING_STATE_UNDO ||
                b->state == BUILDING_STATE_RUBBLE ||
                b->state == BUILDING_STATE_DELETED_BY_GAME) {
                return 1;
            }
            if (b->type != step->buildings[i].type || b->grid_offset != step->buildings[i].grid_offset) {
                return 1;
            }
        }
    }
    return 0;
}

void game_undo_reduce_time_available(void)
{
    if (!game_can_undo()) {
        return;
    }
    if (data.step.timeout_ticks <= 0 || scenario_earthquake_is_in_progress()) {
        data.available = 0;
        clear_buildings();
        window_invalidate();
        return;
    }
    data.step.timeout_ticks--;
    if (game_undo_step_is_outdated(&data.step)) {
        data.available = 0;
        window_invalidate();
    }
}
