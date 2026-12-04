#include "net/link.h"

#include "core/time.h"
#include "net/coop.h"
#include "platform/net.h"
#include "translation/translation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Joining by address: a plain TCP connection, without any check of who is at the other end

#define HOST_SIZE 256
#define MAX_WAYS 4
#define WAYS_REFRESH_MILLIS 5000 // a computer's addresses can change while it hosts

typedef struct {
    net_link link;
    platform_net_socket socket;
    net_end end; // NET_END_NONE while open
    int drained; // receive has said that the link ended
} tcp_link;

typedef struct {
    net_listener listener;
    platform_net_socket socket;
    char host[HOST_SIZE]; // the one local address listened on, or empty for all
    char port[NET_TARGET_MAX];
    char ways[MAX_WAYS][NET_TARGET_MAX];
    int num_ways;
    int ways_changed;
    time_millis ways_found;
} tcp_listener;

extern const net_transport net_transport_tcp;

// Splits "host:port" or "port", in which case the host is empty. Returns whether there is a port.
static int split_address(const char *address, char *host, size_t host_size, const char **port)
{
    const char *colon = strrchr(address, ':');
    if (!colon) {
        host[0] = 0;
        *port = address;
    } else {
        size_t length = colon - address;
        if (length >= host_size) {
            return 0;
        }
        memcpy(host, address, length);
        host[length] = 0;
        *port = colon + 1;
    }
    return **port != 0;
}

static net_link *create_link(platform_net_socket socket)
{
    tcp_link *link = calloc(1, sizeof(tcp_link));
    if (!link) {
        platform_net_close(socket);
        return 0;
    }
    link->link.transport = &net_transport_tcp;
    link->socket = socket;
    return &link->link;
}

static void find_ways(tcp_listener *listener)
{
    char ways[MAX_WAYS][NET_TARGET_MAX];
    memset(ways, 0, sizeof(ways));
    int num_ways = 0;
    if (listener->host[0]) {
        snprintf(ways[num_ways++], NET_TARGET_MAX, "%.200s:%.32s", listener->host, listener->port);
    } else {
        char addresses[MAX_WAYS][PLATFORM_NET_ADDRESS_SIZE];
        int count = platform_net_local_addresses(addresses, MAX_WAYS);
        for (int i = 0; i < count; i++) {
            snprintf(ways[num_ways++], NET_TARGET_MAX, "%s:%.32s", addresses[i], listener->port);
        }
    }
    if (num_ways != listener->num_ways || memcmp(ways, listener->ways, sizeof(ways)) != 0) {
        memcpy(listener->ways, ways, sizeof(ways));
        listener->num_ways = num_ways;
        listener->ways_changed++;
    }
    listener->ways_found = time_get_millis();
}

static net_listener *tcp_listen(const net_options *options, net_end *error)
{
    const char *address = options->get(options->context, "port");
    char host[HOST_SIZE];
    const char *port;
    if (!split_address(address, host, sizeof(host), &port)) {
        *error = NET_END_BAD_INPUT;
        return 0;
    }
    tcp_listener *listener = calloc(1, sizeof(tcp_listener));
    if (!listener) {
        *error = NET_END_LOCAL;
        return 0;
    }
    listener->listener.transport = &net_transport_tcp;
    listener->socket = platform_net_listen(host[0] ? host : 0, port);
    if (listener->socket == PLATFORM_NET_INVALID) {
        free(listener);
        *error = NET_END_LOCAL;
        return 0;
    }
    snprintf(listener->host, sizeof(listener->host), "%s", host);
    snprintf(listener->port, sizeof(listener->port), "%s", port);
    *error = NET_END_NONE;
    return &listener->listener;
}

static void tcp_listener_status(net_listener *base, net_listener_status *status)
{
    tcp_listener *listener = (tcp_listener *) base;
    if (!listener->ways_changed || time_get_millis() - listener->ways_found > WAYS_REFRESH_MILLIS) {
        find_ways(listener);
    }
    memset(status, 0, sizeof(*status));
    status->state = NET_OPEN;
    status->num_ways = listener->num_ways;
    status->ways_changed = listener->ways_changed;
}

static int tcp_listener_way(net_listener *base, int index, net_way *way)
{
    tcp_listener *listener = (tcp_listener *) base;
    if (index < 0 || index >= listener->num_ways) {
        return 0;
    }
    way->kind = NET_WAY_ADDRESS;
    snprintf(way->text, sizeof(way->text), "%s", listener->ways[index]);
    return 1;
}

static net_link *tcp_accept(net_listener *base)
{
    tcp_listener *listener = (tcp_listener *) base;
    platform_net_socket socket = platform_net_accept(listener->socket);
    return socket == PLATFORM_NET_INVALID ? 0 : create_link(socket);
}

static void tcp_listener_close(net_listener *base)
{
    tcp_listener *listener = (tcp_listener *) base;
    platform_net_close(listener->socket);
    free(listener);
}

// Unlike what the contract asks, this waits until the connection is made, a few seconds at most
static net_link *tcp_connect(const char *target, const net_options *options, net_end *error)
{
    char host[HOST_SIZE];
    const char *port;
    if (!split_address(target, host, sizeof(host), &port) || !host[0]) {
        *error = NET_END_BAD_INPUT;
        return 0;
    }
    platform_net_socket socket = platform_net_connect(host, port);
    if (socket == PLATFORM_NET_INVALID) {
        *error = NET_END_UNREACHABLE;
        return 0;
    }
    net_link *link = create_link(socket);
    *error = link ? NET_END_NONE : NET_END_LOCAL;
    return link;
}

static void tcp_status(net_link *base, net_link_status *status)
{
    const tcp_link *link = (const tcp_link *) base;
    memset(status, 0, sizeof(*status));
    status->state = link->end == NET_END_NONE ? NET_OPEN : NET_CLOSED;
    status->stage = NET_STAGE_DONE;
    status->route = NET_ROUTE_UNKNOWN;
    status->end = link->end;
    status->round_trip_millis = -1;
}

static int tcp_send(net_link *base, const void *data, size_t size)
{
    tcp_link *link = (tcp_link *) base;
    if (link->end != NET_END_NONE) {
        return -1;
    }
    int sent = platform_net_send(link->socket, data, size);
    if (sent < 0) {
        link->end = NET_END_PEER;
    }
    return sent;
}

static int tcp_receive(net_link *base, void *data, size_t size)
{
    tcp_link *link = (tcp_link *) base;
    if (link->drained) {
        return -1;
    }
    // even after sending has failed, as bytes may still be waiting
    int received = platform_net_receive(link->socket, data, size);
    if (received < 0) {
        link->drained = 1;
        link->end = NET_END_PEER;
    }
    return received;
}

// What has been taken for sending is left to the system to deliver
static void tcp_close(net_link *base)
{
    tcp_link *link = (tcp_link *) base;
    platform_net_close(link->socket);
    free(link);
}

static const net_field FIELDS[] = {
    // "port", or "address:port" to listen on one local address only
    { "port", TR_COOP_FIELD_PORT, 0, NET_FIELD_TEXT, COOP_DEFAULT_PORT, NET_TARGET_MAX - 1,
        NET_FIELD_ADVANCED | NET_FIELD_HOSTING },
};

const net_transport net_transport_tcp = {
    .api_version = NET_TRANSPORT_API,
    .id = "tcp",
    .name = TR_COOP_TRANSPORT_ADDRESS,
    .capabilities = NET_CAP_ADDRESS,
    .fields = FIELDS,
    .num_fields = sizeof(FIELDS) / sizeof(FIELDS[0]),
    .listen = tcp_listen,
    .listener_status = tcp_listener_status,
    .listener_way = tcp_listener_way,
    .accept = tcp_accept,
    .listener_close = tcp_listener_close,
    .connect = tcp_connect,
    .status = tcp_status,
    .send = tcp_send,
    .receive = tcp_receive,
    .close = tcp_close,
};
