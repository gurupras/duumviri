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
    const char *record_file; // plays alone for the given number of steps, recording into this file
    const char *replay_file; // replays this recording instead
    const char *split_file; // both: play this recording again between them
    int realistic; // host: see coop_split_replay_start()
    int hurry; // both
    const char *campaign; // host: the campaign the city belongs to
    const char *new_campaign; // host: the campaign of the city that replaces it, if another
    int no_files; // guest: takes no files from the host
    int reconnect; // both: the connection is expected to be lost, and the guest joins again when it is
    const char *join_code; // set for a guest who joins with a code instead of an address
    int online; // host: also waits for a guest with a code
    const char *code_file; // host: where to write that code, once there is one
    int guest_view; // the guest looks from this side, if not the same as the host
    // split replay: -1, or the side this player looks from, 0, 2, 4 or 6, with each turning their own view forced on
    int view;
} headless_coop_options;

/**
 * Plays one side of a co-op game without a window, to test it with two processes, or records
 * or replays a game of one player, or plays one side of such a recording.
 *
 * Both sides issue random commands and draw the city now and then, and the guest scrolls its
 * view around. The host stops after the given number of steps, or, when checking the build
 * menu, once the guest has left. A recording run issues the same commands and stops after
 * the given number of steps; with a desync step, it changes the city once behind the
 * recording's back, which a replay must notice. Two playing a recording between them issue
 * nothing else; the host reports how it went and both print the city they end with.
 *
 * @return 0 if the states matched throughout (recording: the run was recorded; replaying: the
 *         recording was played to its end, by one or between two), 1 if not or the game broke
 *         off, 2 if it could not start
 */
int game_headless_coop_run(const headless_coop_options *options);

#endif // GAME_HEADLESS_COOP_H
