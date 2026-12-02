#ifndef GAME_RULES_H
#define GAME_RULES_H

#include "core/buffer.h"
#include "core/config.h"

/**
 * The settings that change how the city behaves: difficulty, gods and the gameplay options.
 * In a shared city every copy uses the host's, without touching the player's own settings.
 */
// Rules are laid out with room for this many options, however many the config has: the size of a city
// on its way to the other player, and in a recording, depends on it
#define GAME_RULES_VALUES 135
#define GAME_RULES_SIZE (4 * (GAME_RULES_VALUES + 2))

/**
 * Writes this player's own rules, GAME_RULES_SIZE bytes
 */
void game_rules_write(buffer *buf);

/**
 * Uses the rules written by game_rules_write() until game_rules_restore()
 * @return 0 if they are not valid, leaving the rules as they were
 */
int game_rules_use(buffer *buf);

/**
 * Goes back to this player's own rules
 */
void game_rules_restore(void);

/**
 * For tests: makes every copy of the rules say whether each player turns their own view, whatever
 * the recording or the host's options say. -1 stops forcing it
 */
void game_rules_force_own_view(int on);

/**
 * @return Whether a test forces the rule, which the hashes of older recordings do not fit
 */
int game_rules_own_view_is_forced(void);

#endif // GAME_RULES_H
