#ifndef BUILDING_CONSTRUCTION_ROUTED_H
#define BUILDING_CONSTRUCTION_ROUTED_H

#include "map/routing.h"

int building_construction_place_road(int measure_only, int x_start, int y_start, int x_end, int y_end);

int building_construction_place_highway(int measure_only, int x_start, int y_start, int x_end, int y_end);

int building_construction_place_aqueduct(int measure_only, int x_start, int y_start, int x_end, int y_end, int *cost);

int building_construction_place_aqueduct_for_reservoir(
    int measure_only, int should_draw, int x_start, int y_start, int x_end, int y_end, int *items);

/**
 * Puts one aqueduct tile back where a ruined one was cleared away. Charges nothing.
 * @return 0, changing nothing, if the tile is taken or an aqueduct no longer fits beside a highway.
 */
int building_construction_restore_aqueduct(int grid_offset);

#endif // BUILDING_CONSTRUCTION_ROUTED_H
