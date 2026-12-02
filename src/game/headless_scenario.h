#ifndef GAME_HEADLESS_SCENARIO_H
#define GAME_HEADLESS_SCENARIO_H

/**
 * Builds, through commands issued from all four sides, a city with everything in it whose
 * look or place depends on the side a player faces. Needs the own-view rule on (--view).
 * @return 1 unless there was no room
 */
int game_headless_scenario_apply(int print);

/** Prints how many of each figure the scenario city has at this moment */
void game_headless_scenario_census(void);

/** Keeps the scenario city standing and staffed; call once per tick */
void game_headless_scenario_tick(void);

#endif // GAME_HEADLESS_SCENARIO_H
