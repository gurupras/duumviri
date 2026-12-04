#ifndef NET_ONLINE_SERVICE_H
#define NET_ONLINE_SERVICE_H

#include "net/link.h"

#include <stddef.h>
#include <stdint.h>

/**
 * @file
 * Talking to the play server: getting a room as host or entering one as guest, passing messages to
 * the other game, and getting the means to connect to it. The protocol is described in the
 * server's source (service.go in duumviri-server).
 */

#define SERVICE_DEFAULT_PORT 7734
#define SERVICE_MAX_FORWARD 1200 // the most one forwarded message holds
#define SERVICE_USER_SIZE 17
#define SERVICE_PASSWORD_SIZE 33

typedef struct play_service play_service;

typedef struct {
    void *context;
    // a message from the other game; a host is told which guest sent it, a guest gets 0
    void (*forwarded)(void *context, uint32_t member, const uint8_t *data, size_t size);
    // the server will now relay between the two; user and password are for its STUN and TURN
    void (*admitted)(void *context, uint32_t member, const char *user, const char *password);
    // in a room, again too after the server had been lost
    void (*registered)(void *context);
} play_service_events;

/**
 * @param server Its name or address, with ":port" if that is not the usual one
 * @param password The server's password to host a game, or 0 to join one
 * @param room The room a guest joins, or -1 for a host
 * @return 0 if it could not be started, with the reason in error
 */
play_service *play_service_open(const char *server, const char *password, int room,
    const play_service_events *events, net_end *error);

void play_service_close(play_service *service);

/**
 * Receives and sends what is due, calling the events from here
 */
void play_service_poll(play_service *service, uint64_t now);

/**
 * @return Why there is no getting into a room, or NET_END_NONE while there still is. Once a room
 * has been had, losing the server is not a failure: it is asked again until it answers.
 */
net_end play_service_failure(const play_service *service);

int play_service_is_registered(const play_service *service);

/**
 * @return The room, once registered
 */
int play_service_room(const play_service *service);

/**
 * @return NET_STAGE_SERVER until the server has answered, then NET_STAGE_HOST until in a room
 */
net_stage play_service_stage(const play_service *service);

/**
 * @return The server's address as text, for connecting through it
 */
const char *play_service_ip(const play_service *service);

uint16_t play_service_port(const play_service *service);

/**
 * Passes a message of at most SERVICE_MAX_FORWARD bytes to the other game, if registered. It may be
 * lost. A host names the guest; a guest passes 0.
 */
void play_service_forward(play_service *service, uint32_t member, const uint8_t *data, size_t size);

/**
 * A host: asks the server to relay for this guest. It may be lost, so ask until admitted.
 */
void play_service_admit(play_service *service, uint32_t member);

/**
 * Asks the server sooner than usual whether it is still there
 */
void play_service_doubt(play_service *service);

#endif // NET_ONLINE_SERVICE_H
