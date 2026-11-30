#include "net.h"

#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__)
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
#define HAS_SOCKETS
#endif
#endif

#ifdef HAS_SOCKETS

#include <limits.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET native_socket;
#else
#include <errno.h>
#include <fcntl.h>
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

#define CONNECT_TIMEOUT_SECONDS 5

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

static int wait_until_connected(native_socket s)
{
    fd_set writable, failed;
    FD_ZERO(&writable);
    FD_ZERO(&failed);
    FD_SET(s, &writable);
    FD_SET(s, &failed);
    struct timeval timeout = { CONNECT_TIMEOUT_SECONDS, 0 };
    if (select((int) s + 1, 0, &writable, &failed, &timeout) <= 0 || FD_ISSET(s, &failed)) {
        return 0;
    }
    int error = 0;
    socklen_t length = sizeof(error);
    return getsockopt(s, SOL_SOCKET, SO_ERROR, (char *) &error, &length) == 0 && !error;
}

platform_net_socket platform_net_connect(const char *host, const char *port)
{
    struct addrinfo *address = resolve(host, port, 0);
    if (!address) {
        return PLATFORM_NET_INVALID;
    }
    native_socket s = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
    if (s != INVALID_SOCKET) {
        if (!prepare_connection(s) || (connect(s, address->ai_addr, (int) address->ai_addrlen) != 0 &&
            (!connect_is_pending() || !wait_until_connected(s)))) {
            close_native(s);
            s = INVALID_SOCKET;
        }
    }
    freeaddrinfo(address);
    return s == INVALID_SOCKET ? PLATFORM_NET_INVALID : (platform_net_socket) s;
}

int platform_net_send(platform_net_socket socket, const void *data, size_t size)
{
    int length = size > INT_MAX ? INT_MAX : (int) size;
    int sent = (int) send((native_socket) socket, data, length, MSG_NOSIGNAL);
    if (sent >= 0) {
        return sent;
    }
    return would_block() ? 0 : -1;
}

int platform_net_receive(platform_net_socket socket, void *data, size_t size)
{
    int length = size > INT_MAX ? INT_MAX : (int) size;
    int received = (int) recv((native_socket) socket, data, length, 0);
    if (received > 0) {
        return received;
    }
    return received < 0 && would_block() ? 0 : -1;
}

void platform_net_close(platform_net_socket socket)
{
    if (socket != PLATFORM_NET_INVALID) {
        close_native((native_socket) socket);
    }
}

int platform_net_local_address(char *address, size_t size)
{
    // connecting a datagram socket sends nothing, it only picks the way out; this address is reserved for examples
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_flags = AI_NUMERICHOST;
    struct addrinfo *outside = 0;
    if (!start_up() || getaddrinfo("192.0.2.1", "9", &hints, &outside) != 0) {
        return 0;
    }
    int found = 0;
    native_socket s = socket(outside->ai_family, outside->ai_socktype, outside->ai_protocol);
    if (s != INVALID_SOCKET) {
        struct sockaddr_in local;
        socklen_t length = sizeof(local);
        found = connect(s, outside->ai_addr, (int) outside->ai_addrlen) == 0 &&
            getsockname(s, (struct sockaddr *) &local, &length) == 0 &&
            getnameinfo((struct sockaddr *) &local, length, address, (socklen_t) size, 0, 0, NI_NUMERICHOST) == 0;
        close_native(s);
    }
    freeaddrinfo(outside);
    return found;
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

platform_net_socket platform_net_connect(const char *host, const char *port)
{
    return PLATFORM_NET_INVALID;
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

int platform_net_local_address(char *address, size_t size)
{
    return 0;
}

#endif
