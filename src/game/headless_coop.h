#ifndef GAME_HEADLESS_COOP_H
#define GAME_HEADLESS_COOP_H

typedef struct {
    const char *save_file; // the host's city; a guest receives it
    const char *host_address; // set for the host
    const char *join_address; // set for the guest
    int steps; // host: how many steps to play together
    int solo_ticks; // host: ticks to play before accepting the guest, from --snapshot TICK
    int hash_interval;
    unsigned int seed; // for the made-up player input
    int desync_step; // both: the guest changes its own city at this step, which the host must repair once
    int rejoin_step; // both: the guest leaves at this step and joins again
    int new_city_step; // host: loads the save file again at this step, which the guest must follow
    int builds; // both: only the guest acts, placing and demolishing everything the build menu offers
    int saves; // both: save the city in every way a player can, and print what was saved
    int tame; // both: only input a city survives, and the host reports how the city is doing
    int wait; // host: checks the choice to keep time stopped until the guest has joined
} headless_coop_options;

/**
 * Plays one side of a co-op game without a window, to test it with two processes.
 *
 * Both sides issue random commands and draw the city now and then, and the guest scrolls its
 * view around. The host stops after the given number of steps, or, when checking the build
 * menu, once the guest has left.
 *
 * @return 0 if the states matched throughout, 1 if not or the game broke off, 2 if it
 *         could not start
 */
int game_headless_coop_run(const headless_coop_options *options);

#endif // GAME_HEADLESS_COOP_H
