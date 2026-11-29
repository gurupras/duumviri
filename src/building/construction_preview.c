#include "construction_preview.h"

#include "core/buffer.h"
#include "game/save_version.h"
#include "map/aqueduct.h"
#include "map/building.h"
#include "map/grid.h"
#include "map/image.h"
#include "map/property.h"
#include "map/routing.h"
#include "map/routing_data.h"
#include "map/sprite.h"
#include "map/terrain.h"

#define TILES (GRID_SIZE * GRID_SIZE)
#define ROUTE_COUNTER_BYTES 16

static struct {
    int terrain[TILES];
    unsigned int image[TILES];
    uint8_t aqueduct[TILES];
    uint8_t aqueduct_backup[TILES];
    uint8_t sprite[TILES];
    uint8_t sprite_backup[TILES];
    uint8_t bitfields[TILES * sizeof(uint16_t)];
    uint8_t edge[TILES];
    uint8_t building_id[TILES * sizeof(uint32_t)];
    uint8_t damage[TILES];
    uint8_t rubble[TILES * sizeof(uint32_t)];
    uint8_t route_counters[ROUTE_COUNTER_BYTES];
    grid_i8 land_citizen;
    grid_i8 land_noncitizen;
    grid_i8 water;
    grid_i8 walls;
} snapshot;

#define BUFFER_FOR(name, array) \
    buffer name; \
    buffer_init(&name, array, sizeof(array))

void building_construction_preview_save_map(void)
{
    for (int i = 0; i < TILES; i++) {
        snapshot.terrain[i] = map_terrain_get(i);
        snapshot.image[i] = map_image_at(i);
    }
    BUFFER_FOR(aqueduct, snapshot.aqueduct);
    BUFFER_FOR(aqueduct_backup, snapshot.aqueduct_backup);
    map_aqueduct_save_state(&aqueduct, &aqueduct_backup);
    BUFFER_FOR(sprite, snapshot.sprite);
    BUFFER_FOR(sprite_backup, snapshot.sprite_backup);
    map_sprite_save_state(&sprite, &sprite_backup);
    BUFFER_FOR(bitfields, snapshot.bitfields);
    BUFFER_FOR(edge, snapshot.edge);
    map_property_save_state(&bitfields, &edge);
    BUFFER_FOR(building_id, snapshot.building_id);
    BUFFER_FOR(damage, snapshot.damage);
    BUFFER_FOR(rubble, snapshot.rubble);
    map_building_save_state(&building_id, &damage, &rubble);
    BUFFER_FOR(route_counters, snapshot.route_counters);
    map_routing_save_state(&route_counters);
    snapshot.land_citizen = terrain_land_citizen;
    snapshot.land_noncitizen = terrain_land_noncitizen;
    snapshot.water = terrain_water;
    snapshot.walls = terrain_walls;
}

void building_construction_preview_restore_map(void)
{
    for (int i = 0; i < TILES; i++) {
        map_terrain_set(i, snapshot.terrain[i]);
        map_image_set(i, snapshot.image[i]);
    }
    BUFFER_FOR(aqueduct, snapshot.aqueduct);
    BUFFER_FOR(aqueduct_backup, snapshot.aqueduct_backup);
    map_aqueduct_load_state(&aqueduct, &aqueduct_backup);
    BUFFER_FOR(sprite, snapshot.sprite);
    BUFFER_FOR(sprite_backup, snapshot.sprite_backup);
    map_sprite_load_state(&sprite, &sprite_backup);
    BUFFER_FOR(bitfields, snapshot.bitfields);
    BUFFER_FOR(edge, snapshot.edge);
    map_property_load_state(&bitfields, &edge);
    BUFFER_FOR(building_id, snapshot.building_id);
    BUFFER_FOR(damage, snapshot.damage);
    BUFFER_FOR(rubble, snapshot.rubble);
    map_building_load_state(&building_id, &damage, &rubble, SAVE_GAME_CURRENT_VERSION);
    BUFFER_FOR(route_counters, snapshot.route_counters);
    map_routing_load_state(&route_counters);
    terrain_land_citizen = snapshot.land_citizen;
    terrain_land_noncitizen = snapshot.land_noncitizen;
    terrain_water = snapshot.water;
    terrain_walls = snapshot.walls;
}
