#ifndef NET_ONLINE_PATH_H
#define NET_ONLINE_PATH_H

#include "net/link.h"

#include <stddef.h>
#include <stdint.h>

/**
 * @file
 * The way to the other game, through ICE: directly if the two networks allow it, else relayed by
 * the play server. An ICE session never changes its way, so to get onto a better one, or off a dead
 * one, another session is made beside it and takes over. The guest decides when; the host follows.
 *
 * libjuice works on a thread of its own; what it receives waits in a locked queue until paths_poll.
 */

#define PATH_MAX_PAYLOAD 1232 // the most paths_send takes
#define PATH_MAX_SEALED (PATH_MAX_PAYLOAD + 64)
#define PATH_MAX_SDP 1100 // the most a description to pass on holds, with its terminating 0

typedef struct paths paths;

typedef struct {
    void *context;
    // protects a datagram; returns its size in out, which holds PATH_MAX_SEALED, or 0
    size_t (*seal)(void *context, const uint8_t *data, size_t size, uint8_t *out);
    // checks and recovers one; returns its size in out, which holds PATH_MAX_SEALED, or 0 to drop it
    size_t (*open)(void *context, const uint8_t *data, size_t size, uint8_t *out);
    // passes a description of a session to the other game, through the play server; it may be lost
    void (*describe)(void *context, uint8_t generation, int relay_only, const char *sdp);
    // a payload the other game sent with paths_send
    void (*received)(void *context, const uint8_t *data, size_t size);
    // what was sent may have been lost: after a silence, or on another way now
    void (*interrupted)(void *context);
} paths_events;

/**
 * @param is_guest Whether this side decides when to make a new session
 * @param relay_only Whether to use the server's relay even if there is a direct way
 * @param now The time, on the clock paths_poll is given
 * @return 0 if out of memory
 */
paths *paths_create(int is_guest, int relay_only, uint64_t now, const paths_events *events);

void paths_destroy(paths *p);

/**
 * Names the server that helps, once it has admitted the two games, and again when it does anew.
 * Nothing is tried before that.
 */
void paths_use_server(paths *p, const char *ip, uint16_t port, const char *user, const char *password);

/**
 * Takes a description the other game passed on
 */
void paths_take(paths *p, uint8_t generation, int relay_only, const char *sdp);

void paths_poll(paths *p, uint64_t now);

/**
 * Sends on the way in use. Like any datagram it may be lost, and is if there is no way now.
 */
void paths_send(paths *p, const uint8_t *data, size_t size);

/**
 * @return Whether there has been a way: from then on paths_send has somewhere to send
 */
int paths_are_connected(const paths *p);

net_route paths_route(const paths *p);

/**
 * @return The round trip in milliseconds, or -1 if unknown
 */
int paths_round_trip(const paths *p);

/**
 * @return When the other game was last heard from over any way, or 0 if never
 */
uint64_t paths_last_heard(const paths *p);

/**
 * @return Whether the way in use has gone quiet or is missing, so that new descriptions must be able
 * to pass through the server
 */
int paths_are_troubled(const paths *p, uint64_t now);

#endif // NET_ONLINE_PATH_H
