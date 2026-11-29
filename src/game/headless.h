#ifndef GAME_HEADLESS_H
#define GAME_HEADLESS_H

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
 * With a capture file, nothing is compared: the save runs once and the city is drawn into the
 * file as raw ARGB8888 frames, one every capture_interval ticks.
 *
 * @return 0 if both runs matched, 1 if they differed, 2 if the run could not be done
 */
int game_headless_run(const headless_options *options);

#endif // GAME_HEADLESS_H
