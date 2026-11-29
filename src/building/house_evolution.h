#ifndef BUILDING_HOUSE_EVOLUTION_H
#define BUILDING_HOUSE_EVOLUTION_H

#include "building/building.h"

/**
 * Evolves/devolves houses if appropriate, and consumes pottery/furniture/oil/wine
 */
void building_house_process_evolve_and_consume_goods(void);

/**
 * Determine the text to show for evolution of a house
 * @param house House to determine text for
 * @param worst_desirability_building The ID of the building with worst contribution to desirability
 * @return Text ID; the house itself is not changed
 */
int building_house_determine_evolve_text(const building *house, int worst_desirability_building);

/**
 * Determine building with worst contribution to desirability
 * @param house House to determine worst building for
 * @return Worst desirability building ID
 */
building_type building_house_determine_worst_desirability_building_type(const building *house);

#endif // BUILDING_HOUSE_EVOLUTION_H
