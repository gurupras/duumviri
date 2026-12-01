#ifndef GAME_UNDO_STEP_H
#define GAME_UNDO_STEP_H

#include "building/building.h"
#include "building/type.h"

/**
 * @file
 * What taking back one build needs. The game keeps this for the last build only; a shared city
 * keeps a copy for each of its players (see shared_undo.h).
 */

#define UNDO_MAX_BUILDINGS 50
#define UNDO_MAX_TYPE_CHANGES 50

typedef struct {
    int timeout_ticks;
    int building_cost;
    building_type type;
    int num_buildings;
    building buildings[UNDO_MAX_BUILDINGS]; // as they were; a slot with id 0 is empty
    struct {
        int num;
        struct {
            unsigned int building_id;
            building_type original_type;
        } items[UNDO_MAX_TYPE_CHANGES];
    } type_changes;
} undo_step;

/**
 * @return The step of the last build, or 0 if that build cannot be undone. A shared city, where
 *         game_can_undo is always false, still gets its steps here.
 */
const undo_step *game_undo_step_of_last_build(void);

/**
 * Keeps the map as it is, which taking a step back restores parts of
 */
void game_undo_step_backup_map(void);

/**
 * Takes a step back. What was kept of the map must be what the map was before the build.
 * Replaces the game's own last build.
 */
void game_undo_step_apply(const undo_step *step);

/**
 * @return 1 if the buildings of the step have since changed so that it cannot be taken back
 */
int game_undo_step_is_outdated(const undo_step *step);

#endif // GAME_UNDO_STEP_H
