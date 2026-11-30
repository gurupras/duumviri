#ifndef GAME_HEADLESS_ROUND_TRIP_H
#define GAME_HEADLESS_ROUND_TRIP_H

/**
 * Checks that saving and loading leaves the scenario's events, formulas and texts as they were,
 * however often it is done. Every join, repair and resumed game in co-op is such a round.
 * Run it on a freshly loaded city. It adds some formulas and texts to have something to compare,
 * and also loads them in the layout of the versions that did not leave an empty slot at the end.
 *
 * @param save_file The file the city is saved to and loaded from, which is removed afterwards
 * @return 0 if all rounds matched, 1 if one did not, 2 if saving or loading failed
 */
int game_headless_round_trip(const char *save_file);

#endif // GAME_HEADLESS_ROUND_TRIP_H
