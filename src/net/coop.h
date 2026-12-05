#ifndef NET_COOP_H
#define NET_COOP_H

#include "net/link.h"

#include <stdint.h>

/**
 * @file
 * Two player co-op in lockstep.
 *
 * The host decides when a tick runs and which commands come before it, and sends each such step
 * to the guest. Both load the same snapshot of the city when the guest joins and then apply the
 * same steps, so only the commands travel. The guest reports a hash of its state, which the host
 * compares with its own. If they differ, the host sends its city again and both reload it. It
 * does the same when the host loads a game or starts another mission.
 *
 * A player alone can have their game recorded: it runs as a host's does, with a file in the
 * guest's place. A replay reads that file as a guest would, and compares the city as it goes.
 *
 * A city may use a custom campaign or community files that the guest lacks. The host lists them
 * before sending the city, and sends those the guest asks for, playing on meanwhile. A guest whose
 * player does not accept files leaves instead, saying what to get. See coop_files.h.
 *
 * Two players can also play a recording again between them. Each has the file and gives a share
 * of its commands as a player would, while the host decides the steps. In the exact way, the host
 * makes the steps as recorded, waiting for the guest's commands, and compares the city with the
 * recording. In the realistic way, time runs as usual and a command takes effect when it arrives.
 */

#define COOP_DEFAULT_PORT "7733"

typedef enum {
    COOP_OFF,
    COOP_WAITING, // the host has no guest yet; the guest has no city yet
    COOP_PLAYING,
    COOP_REPAIRING, // host: the cities differed and the guest does not have the new one yet
} coop_status;

/**
 * Chooses the transport that coop_host() and coop_join() use from here on, "tcp" unless told
 * @param choice Its name, or "name:faults" with the "faults" setting of one made for tests
 * @return Whether such a transport that works with addresses is built in
 */
int coop_use_transport(const char *choice);

/**
 * Starts waiting for a guest
 * @param address "port", or "address:port" to listen on one local address only
 * @return 1 on success
 */
int coop_host(const char *address);

/**
 * @return Whether play over the internet with a code is built in
 */
int coop_has_online(void);

/**
 * Waits for a guest who has a code, in addition to those coop_host() lets in if it has been called,
 * or by itself. Called again, it starts over with another code and the settings as they are now.
 * @return 1 if there is a listener for it; if not, coop_hosting_online() says why while hosting
 */
int coop_host_online(void);

/**
 * @param status Filled with how waiting for a guest with a code stands
 * @return Whether this is a host who asked for that
 */
int coop_hosting_online(net_listener_status *status);

/**
 * @return Whether there is a code to join with, filled into way
 */
int coop_hosting_code(net_way *way);

/**
 * Starts connecting to a host is COOP_WAITING until the host has sent its city, and
 * COOP_OFF with an end reason if that does not come about.
 * @param address "host:port"
 * @return 1 once an attempt has started
 */
int coop_join(const char *address);

/**
 * Like coop_join(), to a host who gave this player a code
 */
int coop_join_code(const char *code);

/**
 * @return Whether the host last joined was joined with a code
 */
int coop_joins_by_code(void);

/**
 * @return Whether this is a player who joined, lost the connection or never got it, and can try again
 */
int coop_can_rejoin(void);

/**
 * Tries once more to reach the host last joined
 * @return 1 once an attempt has started
 */
int coop_rejoin(void);

/**
 * @param status Filled with how the connection to the other player stands, or how the last one ended.
 * Its end is NET_END_NONE if the game rather than the network ended it, as coop_end_reason() says.
 * @return Whether there is or was one since co-op was started or closed
 */
int coop_connection(net_link_status *status);

/**
 * @return Whether the connection that ended had brought both players a city
 */
int coop_lost_city(void);

/**
 * @param status Filled with how waiting for a guest stands
 * @return Whether this is a host
 */
int coop_hosting(net_listener_status *status);

/**
 * @return Whether there is a way in of that index, as counted by coop_hosting(), filled into way
 */
int coop_hosting_way(int index, net_way *way);

/**
 * Sets how often the state is compared, in steps. Only the host's setting counts.
 */
void coop_set_hash_interval(int steps);

/**
 * Ends co-op, a recording or a replay
 */
void coop_close(void);

coop_status coop_get_status(void);

/**
 * @return Whether the other player is connected
 */
int coop_is_connected(void);

/**
 * @return The other player's name as they gave it on connecting, in characters the game can draw.
 * Empty while nobody is connected, until they have said, or if they have none.
 */
const uint8_t *coop_other_name(void);

/**
 * Tells the other player which tile this one points at, for them to see. It changes nothing in the
 * city, and is not recorded. Call it every frame the city is shown.
 * @param grid_offset The tile under the mouse, or 0 if the mouse is not over the map
 */
void coop_share_cursor(int grid_offset);

/**
 * @return The tile the other player points at, or 0 if nobody is connected, they point at no tile, or
 * they have not moved for a few seconds
 */
int coop_other_cursor(void);

/**
 * @return Why the last connection ended, or 0 if none has since co-op was started or closed
 */
const char *coop_end_reason(void);

/**
 * To be called before the city is replaced by loading a game or starting a scenario, or left
 * for good, such as at the end of a mission. A host then stops the shared city, tells the guest,
 * and sends the next one once it is looking at the map. Does nothing for a guest, or without a
 * co-op game.
 */
void coop_city_replaced(void);

/**
 * The host's choice, off when hosting begins, to keep time stopped until the other player has
 * joined. A city then opens paused, and time starts once the guest has it, unless the host has
 * started it by hand before. It means nothing once a guest has had a city.
 */
void coop_set_wait_for_guest(int wait);
int coop_waits_for_guest(void);

/**
 * @return Whether this is a host that no guest has joined yet, to whom the choice above is open
 */
int coop_can_wait_for_guest(void);

/**
 * @return Whether this is a host with a city in play whose guest cannot get it until the host goes
 * back to the map
 */
int coop_guest_is_kept_out(void);

/**
 * @return Whether this is a host who has a guest and has not yet sent it the city in front of it,
 * so that changes made to that city still reach both
 */
int coop_is_preparing_city(void);

/**
 * @return Whether the city in play is not this player's own, so it is saved apart: it came from a
 * co-op host to this player, who joined, or from a recording being played between two. This holds
 * after the connection ends, until another city replaces it
 */
int coop_city_is_borrowed(void);

/**
 * @return How much of the files a city needs has reached the guest, from 0 to 100, or -1 while
 * none are on the way
 */
int coop_files_progress(void);

/**
 * @return 1 for the player who joined, while connected
 */
int coop_is_guest(void);

/**
 * Handles the network and, in a co-op game, runs the simulation
 * @param ticks The number of ticks that are due, which only matters on the host
 * @return 1 if co-op took care of the simulation, 0 if the caller must run the ticks itself
 */
int coop_run(int ticks);

/**
 * @return The number of steps run since the guest joined
 */
unsigned int coop_step_count(void);

/**
 * @return The number of state comparisons that matched, on the host
 */
unsigned int coop_matched_count(void);

/**
 * @return The number of times the host sent its city again because the two differed
 */
unsigned int coop_repair_count(void);

/**
 * @return Whether the two states differ and the host has given up repairing them
 */
int coop_states_differ(void);

/**
 * @return A hash of the whole city
 */
uint64_t coop_state_hash(void);

/**
 * Starts recording this player's own game: every city played from here on, until coop_close().
 * The co-op status stays COOP_OFF meanwhile, and time stops and runs as it does when playing alone.
 * @param path The file to write, or 0 for a new one among the saved games
 * @return 1 on success
 */
int coop_record(const char *path);

int coop_is_recording(void);

/**
 * @return The path of the file being recorded, or else of the last one, empty if there was none
 */
const char *coop_recording_path(void);

/**
 * @return Why a recording stopped by itself or a replay could not start, or 0
 */
const char *coop_recording_problem(void);

typedef enum {
    COOP_REPLAY_GOING,
    COOP_REPLAY_DONE, // reached the end of the recording
    COOP_REPLAY_CUT_SHORT, // the file stops without having been ended, as after a crash
    COOP_REPLAY_DIFFERS, // the city is not the one that was recorded
    COOP_REPLAY_BROKEN // the file makes no sense
} coop_replay_status;

typedef struct {
    unsigned int cities;
    unsigned int steps;
    unsigned int checks; // comparisons that matched
} coop_replay_totals;

/**
 * @return 1 on success
 */
int coop_replay_start(const char *path);

/**
 * Plays the next entry of the recording
 */
coop_replay_status coop_replay_next(void);

const coop_replay_totals *coop_replay_progress(void);

typedef enum {
    COOP_SPLIT_NONE,
    COOP_SPLIT_GOING,
    COOP_SPLIT_DONE, // both played the recording to its end and have the same city
    COOP_SPLIT_FAILED // broke off, see coop_end_reason()
} coop_split_status;

typedef struct {
    unsigned int cities;
    unsigned int commands; // recorded in the cities reached
    unsigned int given; // by this player
    unsigned int checks; // host, the exact way: comparisons with the recording that matched
    unsigned int matched; // host: comparisons between the two players that matched
    int cut_short; // the recording was not ended, as after a crash
    uint64_t hash; // of the city both ended with
} coop_split_totals;

/**
 * Plays a recording again between two players, who give no commands of their own meanwhile.
 * To be called on both right after coop_host() or coop_join(). It ends with the recording,
 * leaving an ordinary co-op game, or with the connection.
 * @param realistic Host: whether commands take effect when they arrive, rather than in the
 *        recorded step
 * @param hurry How many times shorter the recorded waits are, 1 for as recorded. The host's
 *        timer paces the ticks.
 * @return 1 on success, see coop_recording_problem() otherwise
 */
int coop_split_replay_start(const char *path, int realistic, int hurry);

coop_split_status coop_split_replay_status(void);

const coop_split_totals *coop_split_replay_progress(void);

#endif // NET_COOP_H
