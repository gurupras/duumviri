// Built without the renaming: these call the real sendto and recvfrom.
// The faults can also be set for a whole game: NET_FAULT_LOSS=percent.
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef int length_type;
typedef int result_type;
typedef SOCKET socket_type;
typedef int data_size;
#else
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
typedef socklen_t length_type;
typedef ssize_t result_type;
typedef int socket_type;
typedef size_t data_size;
#endif
#include <stdint.h>
#include <stdlib.h>

#include "netfault.h"

volatile int netfault_loss;
volatile int netfault_cut_all;
volatile int netfault_cut_direct;
volatile int netfault_server_port;

result_type netfault_sendto(socket_type s, const char *data, data_size size, int flags,
    const struct sockaddr *to, length_type length);
result_type netfault_recvfrom(socket_type s, char *data, data_size size, int flags, struct sockaddr *from,
    length_type *length);

static int port_of(const struct sockaddr *peer)
{
    if (peer && peer->sa_family == AF_INET) {
        return ntohs(((const struct sockaddr_in *) peer)->sin_port);
    }
    if (peer && peer->sa_family == AF_INET6) {
        return ntohs(((const struct sockaddr_in6 *) peer)->sin6_port);
    }
    return 0;
}

// libjuice wakes its own thread through the loopback interface, which has to keep working
static int is_loopback(const struct sockaddr *peer)
{
    if (peer && peer->sa_family == AF_INET) {
        return (ntohl(((const struct sockaddr_in *) peer)->sin_addr.s_addr) >> 24) == 127;
    }
    if (peer && peer->sa_family == AF_INET6) {
        const struct in6_addr *a = &((const struct sockaddr_in6 *) peer)->sin6_addr;
        return IN6_IS_ADDR_LOOPBACK(a) || (IN6_IS_ADDR_V4MAPPED(a) && ((const unsigned char *) a)[12] == 127);
    }
    return 0;
}

static int lost(const struct sockaddr *peer)
{
    static int asked;
    static uint32_t random = 2463534242u;
    if (!asked) {
        asked = 1;
        const char *loss = getenv("NET_FAULT_LOSS");
        if (loss) {
            netfault_loss = atoi(loss);
        }
    }
    if (is_loopback(peer)) {
        return 0;
    }
    if (netfault_cut_all || (netfault_cut_direct && port_of(peer) != netfault_server_port)) {
        return 1;
    }
    random ^= random << 13;
    random ^= random >> 17;
    random ^= random << 5;
    return (int) (random % 100) < netfault_loss;
}

result_type netfault_sendto(socket_type s, const char *data, data_size size, int flags,
    const struct sockaddr *to, length_type length)
{
    if (lost(to)) {
        return (result_type) size;
    }
    return sendto(s, data, size, flags, to, length);
}

result_type netfault_recvfrom(socket_type s, char *data, data_size size, int flags, struct sockaddr *from,
    length_type *length)
{
    length_type room = length ? *length : 0;
    for (;;) {
        if (length) {
            *length = room;
        }
        result_type got = recvfrom(s, data, size, flags, from, length);
        if (got < 0 || !lost(from)) {
            return got;
        }
    }
}
