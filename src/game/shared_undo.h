#ifndef GAME_SHARED_UNDO_H
#define GAME_SHARED_UNDO_H

/**
 * @file
 * Undo in a shared city: each player can take back their own last build for as long as the game
 * would offer that to a player alone, and as long as nothing since has touched what it built or
 * cleared. Everything here is part of the shared city: both machines call it at the same points
 * with the same results.
 */

#define SHARED_UNDO_MAX_PLAYERS 4

/**
 * Remembers the build that just changed the city as the one the player can undo, if it can be
 * undone at all. Whatever they could undo before is forgotten.
 */
void game_shared_undo_record(int player);

/**
 * @return 1 if the player has a build to undo
 */
int game_shared_undo_is_available(int player);

/**
 * Takes back the player's last build, if it still can be. Either way it is forgotten.
 *
 * @return 1 if the build was taken back
 */
int game_shared_undo_perform(int player);

/**
 * Counts a tick of the city against everything that can be undone
 */
void game_shared_undo_reduce_time_available(void);

/**
 * Forgets everything that could be undone
 */
void game_shared_undo_clear(void);

/**
 * @return 1 if undoing a build would need the building's slot, so that nothing else may take it
 */
int game_shared_undo_contains_building(int building_id);

/** @see game_undo_forget_rubble */
void game_shared_undo_forget_rubble(unsigned int building_id);

/**
 * @return 1 if undoing a build would need the storage's slot, so that nothing else may take it
 */
int game_shared_undo_holds_storage(int storage_id);

#endif // GAME_SHARED_UNDO_H
