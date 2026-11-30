#ifndef FIGURE_ROUTE_H
#define FIGURE_ROUTE_H

#include "core/buffer.h"
#include "figure/figure.h"

void figure_route_clear_all(void);

void figure_route_clean(void);

/**
 * The number of paths kept, which is saved with the city. Someone who borrows paths without
 * changing the city, as the roaming path preview does, puts it back afterwards
 */
unsigned int figure_route_count(void);
void figure_route_set_count(unsigned int count);

void figure_route_add(figure *f);

void figure_route_remove(figure *f);

int figure_route_get_current_direction(int path_id);

void figure_route_advance_tile(int path_id);

void figure_route_save_state(buffer *figures, buffer *buf_paths);

void figure_route_load_state(buffer *figures, buffer *buf_paths, int version);

#endif // FIGURE_ROUTE_H
