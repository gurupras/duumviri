#ifndef GAME_HEADLESS_H
#define GAME_HEADLESS_H

#define HEADLESS_COMMAND_INTERVAL 100

typedef struct {
    const char *save_file;
    int ticks;
    int hash_interval;
    unsigned int clock_seed;
    unsigned int game_seed;
    const char *snapshot_file; // optional
    int snapshot_at;
    int print_pieces; // also print the hash of every piece of the saved game
    const char *capture_file; // optional: draw the city into this file instead of comparing runs
    int capture_interval;
    int commands; // also play a fixed list of player commands
    int sweep; // instead of comparing runs, open windows and report those that change the state
    int previews; // instead of comparing runs, check that drag previews leave no trace, see headless_preview.h
    int fixtures; // 2: build the city with everything that depends on the view (--scenario), instead of the fixtures: set up rare conditions and execute the commands that need them, before running
    int fuzz_events; // instead of comparing runs, give windows this many random input events each
    unsigned int fuzz_seed;
    const char *fuzz_window; // optional
    int fuzz_trace;
    const char *round_trip_file; // instead of comparing runs, see headless_round_trip.h
    int view; // if not -1, look at the city from this side (0, 2, 4 or 6) after loading, to compare views
} headless_options;

/**
 * Runs the simulation without drawing or input, to test that it is deterministic.
 *
 * Loads the save and runs the given number of ticks, then does the same again in the
 * same process, comparing the state hash at every interval. The second run starts from
 * whatever hidden state the first one left behind, so a difference means that loading a
 * save does not fully determine the simulation. The hashes of the first run are printed,
 * so that two processes can be compared with each other.
 *
 * With a snapshot file, each run first plays snapshot_at ticks, saves to that file and loads
 * it. The hashes can then be compared with those of a new process loading the snapshot.
 *
 * With commands, each run also issues a fixed list of player commands, one every
 * HEADLESS_COMMAND_INTERVAL ticks, and prints whether each was applied. Before that, commands
 * with out of range arguments are checked to be refused without changing the state.
 *
 * With sweep, no ticks are run. Each window in a list is opened and drawn on a freshly loaded
 * save, and the windows that change the state by doing so are reported, since in a co-op game
 * only one machine would see that change. The checks of headless_view_state.h run after it.
 *
 * With a capture file, nothing is compared: the save runs once and the city is drawn into the
 * file as raw ARGB8888 frames, one every capture_interval ticks.
 *
 * @return 0 if the checks passed, 1 if one failed, 2 if the run could not be done
 */
int game_headless_run(const headless_options *options);

#endif // GAME_HEADLESS_H
