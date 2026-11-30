#ifndef NET_COOP_H
#define NET_COOP_H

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
 */

#define COOP_DEFAULT_PORT "7733"

typedef enum {
    COOP_OFF,
    COOP_WAITING, // the host has no guest yet; the guest has no city yet
    COOP_PLAYING,
    COOP_REPAIRING, // host: the cities differed and the guest does not have the new one yet
} coop_status;

/**
 * Starts waiting for a guest
 * @param address "port", or "address:port" to listen on one local address only
 * @return 1 on success
 */
int coop_host(const char *address);

/**
 * Connects to a host
 * @param address "host:port"
 * @return 1 on success
 */
int coop_join(const char *address);

/**
 * Sets how often the state is compared, in steps. Only the host's setting counts.
 */
void coop_set_hash_interval(int steps);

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
 * @return Whether the city in play came from a co-op host to this player, who joined. This holds
 * after the connection ends, until another city replaces it
 */
int coop_city_is_from_host(void);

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

#endif // NET_COOP_H
