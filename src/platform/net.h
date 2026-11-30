#ifndef PLATFORM_NET_H
#define PLATFORM_NET_H

#include <stddef.h>
#include <stdint.h>

/**
 * @file
 * Non-blocking TCP sockets, as much as a co-op game needs.
 * On platforms without sockets every function fails.
 */

typedef intptr_t platform_net_socket;

#define PLATFORM_NET_INVALID ((platform_net_socket) -1)

/**
 * Listens for connections
 * @param host Local address to listen on, or 0 for all of them
 * @return The listening socket, or PLATFORM_NET_INVALID
 */
platform_net_socket platform_net_listen(const char *host, const char *port);

/**
 * @return A waiting connection, or PLATFORM_NET_INVALID if there is none
 */
platform_net_socket platform_net_accept(platform_net_socket listener);

/**
 * Connects to a host, waiting a few seconds at most
 * @return The connected socket, or PLATFORM_NET_INVALID
 */
platform_net_socket platform_net_connect(const char *host, const char *port);

/**
 * @return The number of bytes sent, 0 if none can be sent now, or -1 if the connection is lost
 */
int platform_net_send(platform_net_socket socket, const void *data, size_t size);

/**
 * @return The number of bytes received, 0 if there are none now, or -1 if the connection is closed
 */
int platform_net_receive(platform_net_socket socket, void *data, size_t size);

void platform_net_close(platform_net_socket socket);

/**
 * Gets the address other computers on the network most likely reach this one at:
 * the one it would use to send out of its network
 * @return Whether there is one
 */
int platform_net_local_address(char *address, size_t size);

#endif // PLATFORM_NET_H
