#ifndef FIGURETYPE_ANIMAL_H
#define FIGURETYPE_ANIMAL_H

#include "figure/figure.h"

void figure_create_fishing_points(void);

void figure_create_herds(void);

void figure_seagulls_action(figure *f);

void figure_sheep_action(figure *f);

void figure_wolf_action(figure *f);

void figure_zebra_action(figure *f);

void figure_hippodrome_horse_action(figure *f);

void figure_hippodrome_horse_reroute(void);

// The point of the lap the horse is at, counted as for the side the city is looked at from
int figure_hippodrome_horse_view_lane_index(const figure *f);

/**
 * Sets whether previewing a building may move animals out of its way. It must not in a shared
 * city: only the player who is previewing would see them move.
 */
void figure_animal_set_nudge_allowed(int allowed);

void figure_animal_try_nudge_at(int building_center_tile_grid_offset, int animal_tile_offset, int building_size);

#endif // FIGURETYPE_ANIMAL_H
