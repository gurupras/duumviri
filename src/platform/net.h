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
#define PLATFORM_NET_ADDRESS_SIZE 16 // an IPv4 address as text

#define PLATFORM_NET_CLOSED (-1) // the other side closed or reset the connection
#define PLATFORM_NET_LOST (-2) // the way to the other side is gone

typedef enum {
    PLATFORM_NET_CONNECTED,
    PLATFORM_NET_PENDING, // still connecting
    PLATFORM_NET_NO_NAME, // the host name or port could not be looked up
    PLATFORM_NET_REFUSED, // the machine was reached, but nothing listens there
    PLATFORM_NET_UNREACHABLE,
    PLATFORM_NET_FAILED // something on this computer
} platform_net_result;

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
 * Starts connecting to a host. Nothing waits but looking up its name.
 * @param result Filled with PLATFORM_NET_PENDING or PLATFORM_NET_CONNECTED, or else why it failed
 * @return The socket, or PLATFORM_NET_INVALID if it failed
 */
platform_net_socket platform_net_connect(const char *host, const char *port, platform_net_result *result);

/**
 * @return How connecting a socket from platform_net_connect() stands
 */
platform_net_result platform_net_connect_check(platform_net_socket socket);

/**
 * @return The number of bytes sent, 0 if none can be sent now, PLATFORM_NET_CLOSED or PLATFORM_NET_LOST
 */
int platform_net_send(platform_net_socket socket, const void *data, size_t size);

/**
 * @return The number of bytes received, 0 if there are none now, PLATFORM_NET_CLOSED or PLATFORM_NET_LOST
 */
int platform_net_receive(platform_net_socket socket, void *data, size_t size);

void platform_net_close(platform_net_socket socket);

/**
 * An IPv4 address and port to send datagrams to
 */
typedef struct {
    uint32_t ip; // network byte order
    uint16_t port; // host byte order
} platform_net_address;

/**
 * @return A datagram socket on a port the system picks, or PLATFORM_NET_INVALID
 */
platform_net_socket platform_net_udp_open(void);

/**
 * Looks up a host name, which may wait
 * @return Whether it was found
 */
int platform_net_udp_resolve(const char *host, uint16_t port, platform_net_address *address);

/**
 * Sends a datagram, which may get lost without anyone being told
 */
void platform_net_udp_send(platform_net_socket socket, const platform_net_address *to,
    const void *data, size_t size);

/**
 * @return The size of a datagram received into data from the address filled into from, or 0 if none waits
 */
int platform_net_udp_receive(platform_net_socket socket, platform_net_address *from, void *data, size_t size);

/**
 * Gets the IPv4 addresses other computers may reach this one at: those of the network interfaces
 * that are up, without loopback and self-assigned ones. The one used to send out of the local
 * network comes first, then those in the range VPNs such as Tailscale use, then other tunnels.
 * @param addresses Filled with at most max addresses
 * @return How many there are in addresses
 */
int platform_net_local_addresses(char addresses[][PLATFORM_NET_ADDRESS_SIZE], int max);

#endif // PLATFORM_NET_H
