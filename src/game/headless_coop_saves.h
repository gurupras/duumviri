#ifndef GAME_HEADLESS_COOP_SAVES_H
#define GAME_HEADLESS_COOP_SAVES_H

/**
 * Prints what a resumed game has to bring back: campaign, ranks, savings, date and the city's size
 */
void game_headless_coop_saves_print(const char *label);

/**
 * Saves the city as a player can, by name and by quicksave, printing what was saved.
 * The saved files must not show a drag in progress, which this starts if the city allows one.
 *
 * @param name The file saved by name, in the saved games directory
 * @return 0 if saving failed or a drag found its way into the file
 */
int game_headless_coop_saves_write(const char *name);

#endif // GAME_HEADLESS_COOP_SAVES_H
