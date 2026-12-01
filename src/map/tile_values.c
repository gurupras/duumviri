#include "tile_values.h"

#include "map/aqueduct.h"
#include "map/building.h"
#include "map/image.h"
#include "map/property.h"
#include "map/sprite.h"
#include "map/terrain.h"

void map_tile_values_get(int grid_offset, int from_backup, map_tile_values *values)
{
    map_terrain_get_tile(grid_offset, from_backup, values);
    map_building_get_tile(grid_offset, from_backup, values);
    map_image_get_tile(grid_offset, from_backup, values);
    map_property_get_tile(grid_offset, from_backup, values);
    map_aqueduct_get_tile(grid_offset, from_backup, values);
    map_sprite_get_tile(grid_offset, from_backup, values);
}

static uint32_t land_of(const map_tile_values *values)
{
    // water reaching a tile comes from elsewhere
    return values->terrain & ~(uint32_t) (TERRAIN_RESERVOIR_RANGE | TERRAIN_FOUNTAIN_RANGE);
}

int map_tile_values_hold_the_same(const map_tile_values *a, const map_tile_values *b)
{
    return a->building == b->building && land_of(a) == land_of(b) &&
        map_property_covering_of(a->bitfields) == map_property_covering_of(b->bitfields);
}

static uint32_t add_to_hash(uint32_t hash, uint32_t value)
{
    return (hash ^ value) * 16777619u; // FNV-1a, a word at a time
}

uint32_t map_tile_values_add_to_hash(uint32_t hash, const map_tile_values *values)
{
    hash = add_to_hash(hash, values->building);
    hash = add_to_hash(hash, land_of(values));
    return add_to_hash(hash, map_property_covering_of(values->bitfields));
}

int map_tile_values_are_equal(const map_tile_values *a, const map_tile_values *b)
{
    return a->building == b->building && land_of(a) == land_of(b) && a->rubble == b->rubble &&
        a->image == b->image && a->bitfields == b->bitfields && a->edge == b->edge &&
        a->damage == b->damage && a->aqueduct == b->aqueduct && a->sprite == b->sprite;
}

#define TAKE_BACK(field) if (values->field == after->field) { values->field = before->field; }

void map_tile_values_take_back_looks(const map_tile_values *before, const map_tile_values *after,
    map_tile_values *values)
{
    TAKE_BACK(rubble)
    TAKE_BACK(image)
    TAKE_BACK(bitfields)
    TAKE_BACK(edge)
    TAKE_BACK(damage)
    TAKE_BACK(aqueduct)
    TAKE_BACK(sprite)
}

void map_tile_values_set_backup(int grid_offset, const map_tile_values *values)
{
    map_terrain_set_tile_backup(grid_offset, values);
    map_building_set_tile_backup(grid_offset, values);
    map_image_set_tile_backup(grid_offset, values);
    map_property_set_tile_backup(grid_offset, values);
    map_aqueduct_set_tile_backup(grid_offset, values);
    map_sprite_set_tile_backup(grid_offset, values);
}
