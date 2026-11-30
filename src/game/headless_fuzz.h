#ifndef GAME_HEADLESS_FUZZ_H
#define GAME_HEADLESS_FUZZ_H

typedef struct {
    const char *save_file;
    int events; // input events for each starting window
    unsigned int seed;
    unsigned int game_seed;
    const char *window; // optional: only start from the window with this name
    int trace; // print every event
} headless_fuzz_options;

/**
 * Feeds random mouse and keyboard input to every window, with commands discarded, and reports
 * the input that changes the state, since in a co-op game only one machine would see that change.
 *
 * The mouse is first moved over the whole of each window reached from a start.
 * Each starting window begins on a freshly loaded save. Input can lead to other windows, which
 * are fuzzed too for a while. Windows that load or edit games are left at once. A chosen building
 * type is cleared after every event, so nothing is built.
 *
 * A seed, save and window name reproduce the same events.
 *
 * Input can reach everything a player can, including windows that write or delete files, so run
 * this with the file system read only.
 *
 * @return 0 if nothing changed the state, 1 if something did, 2 if the run could not be done
 */
int game_headless_fuzz(const headless_fuzz_options *options);

#endif // GAME_HEADLESS_FUZZ_H
