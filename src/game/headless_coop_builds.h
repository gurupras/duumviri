#ifndef GAME_HEADLESS_COOP_BUILDS_H
#define GAME_HEADLESS_COOP_BUILDS_H

/**
 * Gets the host's city ready before it is shared: the build menu offers everything this city can
 * have, there is money to pay for it, and one building lies in ruins to be repaired.
 */
void game_headless_coop_builds_prepare(void);

/**
 * Runs the guest's side of the check, once per frame while the game is shared: places each thing
 * the build menu offers, in each rotation, and demolishes it again, all through commands.
 * @return 1 once every case has been tried
 */
int game_headless_coop_builds_frame(void);

/**
 * Prints what could not be placed or demolished
 * @return 0 if everything that was tried worked, 1 if not or the check did not finish
 */
int game_headless_coop_builds_report(void);

#endif // GAME_HEADLESS_COOP_BUILDS_H
