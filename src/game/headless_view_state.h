#ifndef GAME_HEADLESS_VIEW_STATE_H
#define GAME_HEADLESS_VIEW_STATE_H

#include "game/headless.h"

/**
 * Checks that what a player looks at cannot change what the city does. In a co-op game the two
 * players draw different parts of the map, and drawing advances the animations kept in the sprite
 * grid, which the state hash leaves out only on the tiles of buildings.
 *
 * Drawing the whole map must leave the saved city as it was, and so must drawing a land tile
 * with a left over sprite. An earthquake under a burning ruin must leave the same city whether
 * or not anybody watched the ruin burn.
 *
 * @return 0 if the checks passed, 1 if one failed, 2 if the run could not be done
 */
int game_headless_view_state_run(const headless_options *options);

#endif // GAME_HEADLESS_VIEW_STATE_H
