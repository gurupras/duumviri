#ifndef NET_SPLIT_REPLAY_H
#define NET_SPLIT_REPLAY_H

#include "game/command.h"
#include "net/recording_file.h"

#include <stddef.h>
#include <stdint.h>

/**
 * @file
 * A recorded game laid out for two players to play it again between them: the cities it went
 * through, the steps and comparisons of each, and who gives which command.
 *
 * The commands only the host may give, and those that stop time or change its speed, are the
 * host's. An undo goes to whoever got the build before it, and the others go to the two players in
 * turn. Replayed exactly, each is still applied as the command of whoever gave it in the recorded game.
 */

// the most commands a recorded step may hold
#define SPLIT_REPLAY_MAX_STEP_COMMANDS 256

typedef struct {
    size_t offset;
    size_t size;
} split_bytes;

typedef struct {
    game_command command; // as recorded
    int by_guest; // which of the two gives it now
    int ticks_before; // ticks that had run in this city when it was applied
    uint32_t wait_millis; // how long after the last of those, or after arriving
} split_command;

typedef struct {
    int run_tick;
    uint32_t wait_millis; // since the tick before it, or arriving
    int first_command;
    int num_commands;
    int first_check; // the comparisons to make after it
    int num_checks;
} split_step;

typedef struct {
    split_bytes city; // as a co-op host sends it
    uint32_t wait_millis; // since the last tick in the city before this one
    int first_step;
    int num_steps;
    int num_ticks;
    int first_command;
    int num_commands;
    int num_guest_commands;
    int first_check; // the comparisons to make on arriving
    int num_checks;
} split_city;

/**
 * Reads a whole recording
 * @param origin What made the recording
 * @return 1 on success, 0 if it cannot be read or holds no city
 */
int split_replay_load(const char *path, recording_origin *origin);

void split_replay_close(void);

/**
 * @return A number that two players with the same recording share
 */
uint64_t split_replay_fingerprint(void);

/**
 * @return Whether the recording stops without having been ended, as after a crash
 */
int split_replay_is_cut_short(void);

int split_replay_num_cities(void);
const split_city *split_replay_city(int index);
const split_step *split_replay_step(int index);
const split_command *split_replay_command(int index);
const split_bytes *split_replay_check(int index);
const uint8_t *split_replay_bytes(const split_bytes *bytes);

#endif // NET_SPLIT_REPLAY_H
