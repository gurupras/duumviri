#ifndef MAP_TILE_VALUES_H
#define MAP_TILE_VALUES_H

#include <stdint.h>

/**
 * @file
 * Everything the undo of a build gives back to one tile of the map.
 *
 * Each of the map layers can be read as it is now or as it was kept before the last build, and can
 * have what was kept replaced, tile by tile.
 */
typedef struct {
    uint32_t terrain;
    uint32_t building;
    uint32_t rubble;
    uint32_t image;
    uint16_t bitfields;
    uint8_t edge;
    uint8_t damage;
    uint8_t aqueduct;
    uint8_t sprite;
} map_tile_values;

/** Fills in the values of a tile, as they are now or as they were kept */
void map_tile_values_get(int grid_offset, int from_backup, map_tile_values *values);

/**
 * @return 1 if the same stands on both: the building, the land and its covering. Looks, and what
 *         reaches a tile from elsewhere, do not count.
 */
int map_tile_values_hold_the_same(const map_tile_values *a, const map_tile_values *b);

/** Folds what map_tile_values_hold_the_same compares into a running hash */
uint32_t map_tile_values_add_to_hash(uint32_t hash, const map_tile_values *values);

/** @return 1 if everything about the two is the same, apart from water reaching them */
int map_tile_values_are_equal(const map_tile_values *a, const map_tile_values *b);

/**
 * Gives a tile its old looks back: whatever of them is still as it was after the change goes back
 * to how it was before. What stands on the tile is not touched.
 */
void map_tile_values_take_back_looks(const map_tile_values *before, const map_tile_values *after,
    map_tile_values *values);

/**
 * Replaces what was kept of a tile, which a restore of the layers then puts back. Water reaching
 * the tile stays as it is now.
 */
void map_tile_values_set_backup(int grid_offset, const map_tile_values *values);

#endif // MAP_TILE_VALUES_H
