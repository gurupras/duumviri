#include "net.h"

#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__)
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
#define HAS_SOCKETS
#endif
#endif

#ifdef HAS_SOCKETS

#include <limits.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET native_socket;
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int native_socket;
#define INVALID_SOCKET (-1)
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define MAX_LOCAL_ADDRESSES 16
#define MAX_INTERFACES 64

static int start_up(void)
{
#ifdef _WIN32
    static int started;
    if (!started) {
        WSADATA wsa;
        started = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }
    return started;
#else
    return 1;
#endif
}

static void close_native(native_socket s)
{
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

static int would_block(void)
{
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}

static int connect_is_pending(void)
{
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EINPROGRESS;
#endif
}

static int make_non_blocking(native_socket s)
{
#ifdef _WIN32
    u_long enabled = 1;
    return ioctlsocket(s, FIONBIO, &enabled) == 0;
#else
    int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

// Small messages are sent every tick, so they must not wait to be combined
static int prepare_connection(native_socket s)
{
    int enabled = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *) &enabled, sizeof(enabled));
#ifdef SO_NOSIGPIPE
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, (const char *) &enabled, sizeof(enabled));
#endif
    return make_non_blocking(s);
}

static struct addrinfo *resolve(const char *host, const char *port, int passive)
{
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = passive ? AI_PASSIVE : 0;
    struct addrinfo *addresses = 0;
    if (!start_up() || getaddrinfo(host, port, &hints, &addresses) != 0) {
        return 0;
    }
    return addresses;
}

platform_net_socket platform_net_listen(const char *host, const char *port)
{
    struct addrinfo *address = resolve(host, port, 1);
    if (!address) {
        return PLATFORM_NET_INVALID;
    }
    native_socket s = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
    if (s != INVALID_SOCKET) {
#ifndef _WIN32
        // allows hosting again right after a game ends
        int enabled = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
#endif
        if (bind(s, address->ai_addr, (int) address->ai_addrlen) != 0 || listen(s, 1) != 0 ||
            !make_non_blocking(s)) {
            close_native(s);
            s = INVALID_SOCKET;
        }
    }
    freeaddrinfo(address);
    return s == INVALID_SOCKET ? PLATFORM_NET_INVALID : (platform_net_socket) s;
}

platform_net_socket platform_net_accept(platform_net_socket listener)
{
    native_socket s = accept((native_socket) listener, 0, 0);
    if (s == INVALID_SOCKET) {
        return PLATFORM_NET_INVALID;
    }
    if (!prepare_connection(s)) {
        close_native(s);
        return PLATFORM_NET_INVALID;
    }
    return (platform_net_socket) s;
}

static int last_error(void)
{
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

static int is_path_loss(int error)
{
#ifdef _WIN32
    return error == WSAETIMEDOUT || error == WSAENETUNREACH || error == WSAEHOSTUNREACH ||
        error == WSAENETDOWN || error == WSAENETRESET || error == WSAEHOSTDOWN;
#else
    return error == ETIMEDOUT || error == ENETUNREACH || error == EHOSTUNREACH ||
        error == ENETDOWN || error == ENETRESET || error == EHOSTDOWN;
#endif
}

static platform_net_result why_not_connected(int error)
{
#ifdef _WIN32
    if (error == WSAECONNREFUSED) {
        return PLATFORM_NET_REFUSED;
    }
#else
    if (error == ECONNREFUSED) {
        return PLATFORM_NET_REFUSED;
    }
#endif
    return is_path_loss(error) ? PLATFORM_NET_UNREACHABLE : PLATFORM_NET_FAILED;
}

platform_net_socket platform_net_connect(const char *host, const char *port, platform_net_result *result)
{
    struct addrinfo *address = resolve(host, port, 0);
    if (!address) {
        *result = PLATFORM_NET_NO_NAME;
        return PLATFORM_NET_INVALID;
    }
    *result = PLATFORM_NET_FAILED;
    native_socket s = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
    if (s != INVALID_SOCKET && prepare_connection(s)) {
        if (connect(s, address->ai_addr, (int) address->ai_addrlen) == 0) {
            *result = PLATFORM_NET_CONNECTED;
        } else {
            int pending = connect_is_pending();
            *result = pending ? PLATFORM_NET_PENDING : why_not_connected(last_error());
        }
    }
    freeaddrinfo(address);
    if (*result == PLATFORM_NET_CONNECTED || *result == PLATFORM_NET_PENDING) {
        return (platform_net_socket) s;
    }
    if (s != INVALID_SOCKET) {
        close_native(s);
    }
    return PLATFORM_NET_INVALID;
}

platform_net_result platform_net_connect_check(platform_net_socket socket)
{
    native_socket s = (native_socket) socket;
    fd_set writable, failed;
    FD_ZERO(&writable);
    FD_ZERO(&failed);
    FD_SET(s, &writable);
    FD_SET(s, &failed);
    struct timeval no_wait = { 0, 0 };
    int ready = select((int) s + 1, 0, &writable, &failed, &no_wait);
    if (ready == 0 || (ready < 0 && would_block())) {
        return PLATFORM_NET_PENDING;
    }
    int error = 0;
    socklen_t length = sizeof(error);
    if (ready < 0 || getsockopt(s, SOL_SOCKET, SO_ERROR, (char *) &error, &length) != 0) {
        return PLATFORM_NET_FAILED;
    }
    if (error) {
        return why_not_connected(error);
    }
    return FD_ISSET(s, &writable) ? PLATFORM_NET_CONNECTED : PLATFORM_NET_UNREACHABLE;
}

int platform_net_send(platform_net_socket socket, const void *data, size_t size)
{
    int length = size > INT_MAX ? INT_MAX : (int) size;
    int sent = (int) send((native_socket) socket, data, length, MSG_NOSIGNAL);
    if (sent >= 0) {
        return sent;
    }
    if (would_block()) {
        return 0;
    }
    return is_path_loss(last_error()) ? PLATFORM_NET_LOST : PLATFORM_NET_CLOSED;
}

int platform_net_receive(platform_net_socket socket, void *data, size_t size)
{
    int length = size > INT_MAX ? INT_MAX : (int) size;
    int received = (int) recv((native_socket) socket, data, length, 0);
    if (received > 0) {
        return received;
    }
    if (received == 0) {
        return PLATFORM_NET_CLOSED;
    }
    if (would_block()) {
        return 0;
    }
    return is_path_loss(last_error()) ? PLATFORM_NET_LOST : PLATFORM_NET_CLOSED;
}

void platform_net_close(platform_net_socket socket)
{
    if (socket != PLATFORM_NET_INVALID) {
        close_native((native_socket) socket);
    }
}

platform_net_socket platform_net_udp_open(void)
{
    if (!start_up()) {
        return PLATFORM_NET_INVALID;
    }
    native_socket s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET) {
        return PLATFORM_NET_INVALID;
    }
    struct sockaddr_in any;
    memset(&any, 0, sizeof(any));
    any.sin_family = AF_INET;
    if (bind(s, (struct sockaddr *) &any, sizeof(any)) != 0 || !make_non_blocking(s)) {
        close_native(s);
        return PLATFORM_NET_INVALID;
    }
#ifdef _WIN32
    // otherwise a "port unreachable" answer to an earlier datagram makes later receives fail
    BOOL report = FALSE;
    DWORD returned = 0;
    WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12), &report, sizeof(report), 0, 0, &returned, 0, 0);
#endif
    return (platform_net_socket) s;
}

int platform_net_udp_resolve(const char *host, uint16_t port, platform_net_address *address)
{
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    struct addrinfo *found = 0;
    if (!start_up() || getaddrinfo(host, 0, &hints, &found) != 0 || !found) {
        return 0;
    }
    address->ip = ((const struct sockaddr_in *) found->ai_addr)->sin_addr.s_addr;
    address->port = port;
    freeaddrinfo(found);
    return 1;
}

void platform_net_udp_send(platform_net_socket socket, const platform_net_address *to,
    const void *data, size_t size)
{
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = to->ip;
    a.sin_port = htons(to->port);
    sendto((native_socket) socket, data, (int) size, MSG_NOSIGNAL, (struct sockaddr *) &a, sizeof(a));
}

int platform_net_udp_receive(platform_net_socket socket, platform_net_address *from, void *data, size_t size)
{
    struct sockaddr_in a;
    socklen_t length = sizeof(a);
    int received = (int) recvfrom((native_socket) socket, data, (int) size, 0, (struct sockaddr *) &a, &length);
    if (received <= 0) {
        return 0;
    }
    from->ip = a.sin_addr.s_addr;
    from->port = ntohs(a.sin_port);
    return received;
}

// The address this computer would send out of its network from, in host byte order, or 0
static uint32_t address_of_the_way_out(void)
{
    // connecting a datagram socket sends nothing, it only picks the way out; this address is reserved for examples
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_flags = AI_NUMERICHOST;
    struct addrinfo *outside = 0;
    if (getaddrinfo("192.0.2.1", "9", &hints, &outside) != 0) {
        return 0;
    }
    uint32_t found = 0;
    native_socket s = socket(outside->ai_family, outside->ai_socktype, outside->ai_protocol);
    if (s != INVALID_SOCKET) {
        struct sockaddr_in local;
        socklen_t length = sizeof(local);
        if (connect(s, outside->ai_addr, (int) outside->ai_addrlen) == 0 &&
            getsockname(s, (struct sockaddr *) &local, &length) == 0) {
            found = ntohl(local.sin_addr.s_addr);
        }
        close_native(s);
    }
    freeaddrinfo(outside);
    return found;
}

typedef struct {
    uint32_t way_out;
    int count;
    uint32_t address[MAX_LOCAL_ADDRESSES];
    int rank[MAX_LOCAL_ADDRESSES];
} address_list;

// Keeps the list sorted by how likely the other player is to need the address; the least likely drop off
static void add_address(address_list *list, uint32_t address, int is_tunnel)
{
    // nothing, loopback (127/8) and what a computer gives itself when no network gives it one (169.254/16)
    if (!address || address >> 24 == 127 || address >> 16 == 0xa9fe) {
        return;
    }
    for (int i = 0; i < list->count; i++) {
        if (list->address[i] == address) {
            return;
        }
    }
    int is_shared_range = address >> 22 == 0x64400000u >> 22; // 100.64/10
    int rank = address == list->way_out ? 0 : is_shared_range ? 1 : is_tunnel ? 2 : 3;
    int position = 0;
    while (position < list->count && list->rank[position] <= rank) {
        position++;
    }
    if (position == MAX_LOCAL_ADDRESSES) {
        return;
    }
    if (list->count < MAX_LOCAL_ADDRESSES) {
        list->count++;
    }
    for (int i = list->count - 1; i > position; i--) {
        list->address[i] = list->address[i - 1];
        list->rank[i] = list->rank[i - 1];
    }
    list->address[position] = address;
    list->rank[position] = rank;
}

static void add_interface_addresses(address_list *list)
{
#ifdef _WIN32
    // part of the socket library, so nothing else needs to be linked
    native_socket s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET) {
        return;
    }
    INTERFACE_INFO interfaces[MAX_INTERFACES];
    DWORD bytes = 0;
    if (WSAIoctl(s, SIO_GET_INTERFACE_LIST, 0, 0, interfaces, sizeof(interfaces), &bytes, 0, 0) == 0) {
        for (unsigned int i = 0; i < bytes / sizeof(INTERFACE_INFO); i++) {
            u_long flags = interfaces[i].iiFlags;
            if ((flags & IFF_UP) && !(flags & IFF_LOOPBACK)) {
                add_address(list, ntohl(interfaces[i].iiAddress.AddressIn.sin_addr.s_addr),
                    (flags & IFF_POINTTOPOINT) != 0);
            }
        }
    }
    close_native(s);
#else
    struct ifaddrs *interfaces = 0;
    if (getifaddrs(&interfaces) != 0) {
        return;
    }
    for (struct ifaddrs *i = interfaces; i; i = i->ifa_next) {
        // not running: nothing is plugged in or connected on the other end
        if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_UP) &&
            (i->ifa_flags & IFF_RUNNING) && !(i->ifa_flags & IFF_LOOPBACK)) {
            const struct sockaddr_in *address = (const struct sockaddr_in *) i->ifa_addr;
            add_address(list, ntohl(address->sin_addr.s_addr), (i->ifa_flags & IFF_POINTOPOINT) != 0);
        }
    }
    freeifaddrs(interfaces);
#endif
}

int platform_net_local_addresses(char addresses[][PLATFORM_NET_ADDRESS_SIZE], int max)
{
    if (!start_up()) {
        return 0;
    }
    address_list list;
    list.count = 0;
    list.way_out = address_of_the_way_out();
    add_interface_addresses(&list);
    int count = list.count < max ? list.count : max;
    for (int i = 0; i < count; i++) {
        uint32_t a = list.address[i];
        snprintf(addresses[i], PLATFORM_NET_ADDRESS_SIZE, "%u.%u.%u.%u",
            (unsigned int) (a >> 24), (unsigned int) (a >> 16 & 0xff), (unsigned int) (a >> 8 & 0xff),
            (unsigned int) (a & 0xff));
    }
    return count;
}

#else

platform_net_socket platform_net_listen(const char *host, const char *port)
{
    return PLATFORM_NET_INVALID;
}

platform_net_socket platform_net_accept(platform_net_socket listener)
{
    return PLATFORM_NET_INVALID;
}

platform_net_socket platform_net_connect(const char *host, const char *port, platform_net_result *result)
{
    *result = PLATFORM_NET_FAILED;
    return PLATFORM_NET_INVALID;
}

platform_net_result platform_net_connect_check(platform_net_socket socket)
{
    return PLATFORM_NET_FAILED;
}

int platform_net_send(platform_net_socket socket, const void *data, size_t size)
{
    return -1;
}

int platform_net_receive(platform_net_socket socket, void *data, size_t size)
{
    return -1;
}

void platform_net_close(platform_net_socket socket)
{}

platform_net_socket platform_net_udp_open(void)
{
    return PLATFORM_NET_INVALID;
}

int platform_net_udp_resolve(const char *host, uint16_t port, platform_net_address *address)
{
    return 0;
}

void platform_net_udp_send(platform_net_socket socket, const platform_net_address *to,
    const void *data, size_t size)
{}

int platform_net_udp_receive(platform_net_socket socket, platform_net_address *from, void *data, size_t size)
{
    return 0;
}

int platform_net_local_addresses(char addresses[][PLATFORM_NET_ADDRESS_SIZE], int max)
{
    return 0;
}

#endif
