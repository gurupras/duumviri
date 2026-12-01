#ifndef GAME_UNDO_H
#define GAME_UNDO_H

#include "building/building.h"

int game_can_undo(void);

/**
 * Undo is allowed by default. It has to be off while the city is shared: the last build kept here
 * is whatever this player's machine did last, and what can be undone also decides which building
 * slots are free. A shared city undoes through shared_undo.h instead.
 */
void game_undo_set_allowed(int allowed);

void game_undo_disable(void);

/**
 * @return A number that changes with every call of game_undo_disable, which tells the undo of a
 *         shared city that something happened to end a lone player's
 */
unsigned int game_undo_times_disabled(void);

/**
 * To be called when clearing rubble does away with the building it was the rubble of. Undoing
 * brings such rubble back as plain rubble: left naming a building that is gone, clearing it again
 * would destroy whatever had taken that building's slot by then.
 */
void game_undo_forget_rubble(unsigned int building_id);

void game_undo_add_building(building *b);

void game_undo_adjust_building(building *b);

void game_undo_record_building_type(building *b);

void game_undo_restore_building_types(void);

int game_undo_contains_building(int building_id);

void game_undo_restore_building_state(void);

void game_undo_restore_map(int include_properties);

int game_undo_start_build(building_type type);

void game_undo_finish_build(int cost);

void game_undo_perform(void);

void game_undo_reduce_time_available(void);

#endif // GAME_UNDO_H
