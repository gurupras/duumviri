// Checks every built-in transport that joins by address against doc/network-transports.md,
// over the loopback interface. Usage: net_conformance [PORT [FAULTS]]
// The faults are given to the "fake" transport. Exits with 0 if all checks passed.

#include "core/time.h"
#include "net/link.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#define STREAM_SIZE (1024 * 1024)
#define PATIENCE_MILLIS 60000

static const char *faults = "seed=7,delay=15,chunk=1500,every=400,stall=60,connect=150";
static const char *listen_address;
static const char *transport_id;
static int failures;

static time_millis real_millis(void)
{
#ifdef _WIN32
    return GetTickCount();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (time_millis) (now.tv_sec * 1000 + now.tv_nsec / 1000000);
#endif
}

static void tick(const net_transport *transport)
{
#ifdef _WIN32
    Sleep(1);
#else
    struct timespec pause = { 0, 200000 };
    nanosleep(&pause, 0);
#endif
    time_set_millis(real_millis());
    if (transport->poll) {
        transport->poll();
    }
}

static int check(int ok, const char *what)
{
    printf("%s: %s: %s\n", transport_id, ok ? "ok" : "FAILED", what);
    if (!ok) {
        failures++;
    }
    return ok;
}

static const char *option(void *context, const char *key)
{
    if (strcmp(key, "port") == 0) {
        return listen_address;
    }
    return strcmp(key, "faults") == 0 ? faults : "";
}

static net_state state_of(net_link *link)
{
    net_link_status status;
    net_link_get_status(link, &status);
    return status.state;
}

static net_end end_of(net_link *link)
{
    net_link_status status;
    net_link_get_status(link, &status);
    return status.end;
}

typedef struct {
    net_link *guest;
    net_link *host;
} pair;

// Connects a guest to the listener, checking the way there
static int connect_pair(const net_transport *transport, net_listener *listener, const char *target, pair *p)
{
    net_options options = { option, 0 };
    net_end error = NET_END_NONE;
    time_millis start = real_millis();
    p->host = 0;
    p->guest = transport->connect(target, &options, &error);
    if (!check(p->guest != 0, "connect returns a link")) {
        return 0;
    }
    check(real_millis() - start < 500, "connect does not wait");
    int quiet_while_connecting = 1;
    int went_back = 0;
    int opened = 0;
    while (real_millis() - start < PATIENCE_MILLIS && (!p->host || !opened)) {
        tick(transport);
        char byte = 0;
        if (state_of(p->guest) == NET_CONNECTING) {
            went_back |= opened;
            // it can open between the two calls
            int sent = net_link_send(p->guest, &byte, 0);
            int received = net_link_receive(p->guest, &byte, 1);
            quiet_while_connecting &= sent == 0 && received == 0;
        } else if (state_of(p->guest) == NET_OPEN) {
            opened = 1;
        } else {
            break;
        }
        if (!p->host) {
            p->host = net_listener_accept(listener);
        }
    }
    check(quiet_while_connecting && !went_back, "nothing moves while connecting");
    return check(p->host && opened, "both ends open");
}

static uint8_t pattern(size_t at, int direction)
{
    return (uint8_t) (at * 31 + (at >> 8) * 7 + direction);
}

static void check_stream(const net_transport *transport, pair *p)
{
    static uint8_t chunk[8192];
    net_link *ends[2] = { p->guest, p->host };
    size_t sent[2] = { 0, 0 };
    size_t received[2] = { 0, 0 };
    int intact = 1;
    int alive = 1;
    uint32_t random = 12345;
    time_millis start = real_millis();
    while (alive && real_millis() - start < PATIENCE_MILLIS &&
        (received[0] < STREAM_SIZE || received[1] < STREAM_SIZE)) {
        tick(transport);
        for (int from = 0; from < 2; from++) {
            random = random * 1103515245 + 12345;
            size_t size = 1 + (random >> 8) % sizeof(chunk);
            if (size > STREAM_SIZE - sent[from]) {
                size = STREAM_SIZE - sent[from];
            }
            for (size_t i = 0; i < size; i++) {
                chunk[i] = pattern(sent[from] + i, from);
            }
            if (size) {
                int taken = net_link_send(ends[from], chunk, size);
                alive &= taken >= 0 && (size_t) taken <= size;
                sent[from] += taken > 0 ? taken : 0;
            }
            for (int i = 0; i < 64; i++) {
                int count = net_link_receive(ends[!from], chunk, sizeof(chunk));
                alive &= count >= 0;
                if (count <= 0) {
                    break;
                }
                for (int j = 0; j < count; j++) {
                    intact &= chunk[j] == pattern(received[from] + j, from);
                }
                received[from] += count;
            }
        }
    }
    check(alive && received[0] == STREAM_SIZE && received[1] == STREAM_SIZE, "a megabyte arrives each way");
    check(intact, "the bytes arrive in order");

    // with nothing reading, sending has to stop being taken at some point
    size_t taken = 0;
    int stopped = 0;
    memset(chunk, 0, sizeof(chunk));
    time_millis last_taken = real_millis();
    start = last_taken;
    while (!stopped && taken < 256 * 1024 * 1024 && real_millis() - start < PATIENCE_MILLIS) {
        tick(transport);
        int count = net_link_send(p->guest, chunk, sizeof(chunk));
        if (count < 0) {
            break;
        }
        if (count > 0) {
            taken += count;
            last_taken = real_millis();
        } else {
            stopped = real_millis() - last_taken > 1000;
        }
    }
    check(stopped, "send takes no more when nothing is read");
}

static void check_close(const net_transport *transport, net_listener *listener, const char *target)
{
    pair p;
    if (!connect_pair(transport, listener, target, &p)) {
        return;
    }
    static const char words[] = "refused, and here is why";
    size_t sent = 0;
    time_millis start = real_millis();
    while (sent < sizeof(words) && real_millis() - start < PATIENCE_MILLIS) {
        tick(transport);
        int count = net_link_send(p.host, words + sent, sizeof(words) - sent);
        if (count < 0) {
            break;
        }
        sent += count;
    }
    net_link_close(p.host);
    char got[sizeof(words)];
    size_t size = 0;
    int ended = 0;
    start = real_millis();
    while (!ended && real_millis() - start < PATIENCE_MILLIS) {
        tick(transport);
        char byte;
        int count = net_link_receive(p.guest, &byte, 1);
        if (count < 0) {
            ended = 1;
        } else if (count && size < sizeof(got)) {
            got[size++] = byte;
        }
    }
    check(size == sizeof(words) && memcmp(got, words, size) == 0, "what was sent before closing arrives");
    char byte;
    check(ended && net_link_receive(p.guest, &byte, 1) == -1, "then receive says the link ended, and stays so");
    check(state_of(p.guest) == NET_CLOSED && end_of(p.guest) == NET_END_PEER, "ended by the other side");
    net_link_close(p.guest);
}

// An attempt that must come to nothing, with one of two reasons
static void check_failure(const net_transport *transport, const char *target, net_end expected, net_end or_else,
    const char *what)
{
    net_options options = { option, 0 };
    net_end error = NET_END_NONE;
    time_millis start = real_millis();
    time_set_millis(start);
    net_link *link = transport->connect(target, &options, &error);
    if (link) {
        while (state_of(link) == NET_CONNECTING && real_millis() - start < PATIENCE_MILLIS) {
            tick(transport);
        }
        error = state_of(link) == NET_CLOSED ? end_of(link) : NET_END_NONE;
        char byte;
        if (error != NET_END_NONE && net_link_receive(link, &byte, 1) != -1) {
            error = NET_END_NONE;
        }
        net_link_close(link);
    }
    if (!check(error == expected || error == or_else, what)) {
        printf("%s: ended with %d after %u ms\n", transport_id, (int) error, (unsigned) (real_millis() - start));
    }
}

static void check_transport(const net_transport *transport, int port)
{
    transport_id = transport->id;
    static char address[64], nobody[64];
    snprintf(address, sizeof(address), "127.0.0.1:%d", port);
    snprintf(nobody, sizeof(nobody), "127.0.0.1:%d", port + 1);
    listen_address = address;
    check(transport->api_version == NET_TRANSPORT_API, "built for this interface");

    net_options options = { option, 0 };
    net_end error = NET_END_NONE;
    time_set_millis(real_millis());
    net_listener *listener = transport->listen(&options, &error);
    if (!check(listener != 0, "listen")) {
        return;
    }
    net_listener_status status;
    transport->listener_status(listener, &status);
    net_way way;
    check(status.state == NET_OPEN && status.num_ways == 1 && transport->listener_way(listener, 0, &way) &&
        way.kind == NET_WAY_ADDRESS && strcmp(way.text, address) == 0, "the listener says how to get in");
    check(!transport->listener_way(listener, status.num_ways, &way), "and no more than that");
    check(!net_listener_accept(listener), "nobody to accept yet");

    pair p;
    if (connect_pair(transport, listener, address, &p)) {
        check_stream(transport, &p);
    }
    net_link_close(p.guest);
    net_link_close(p.host);
    check_close(transport, listener, address);
    net_listener_close(listener);

    check_failure(transport, nobody, NET_END_REFUSED, NET_END_REFUSED, "nobody listening is refused");
    check_failure(transport, "no-port-here", NET_END_BAD_INPUT, NET_END_BAD_INPUT, "no port is bad input");
    check_failure(transport, "127.0.0.1:port", NET_END_BAD_INPUT, NET_END_BAD_INPUT, "a word for a port is bad input");
    check_failure(transport, "nobody.invalid:7733", NET_END_NOT_FOUND, NET_END_NOT_FOUND, "an unknown name");
    // an address set aside for documentation, which nothing answers; without a route it fails at once
    check_failure(transport, "192.0.2.1:7733", NET_END_UNREACHABLE, NET_END_LOCAL, "a silent address is given up");
    net_link_close(0);
    net_listener_close(0);
}

int main(int argc, char **argv)
{
    int port = argc > 1 ? atoi(argv[1]) : 27950;
    if (argc > 2) {
        faults = argv[2];
    }
    int checked = 0;
    for (int i = 0; i < net_num_transports(); i++) {
        const net_transport *transport = net_transport_at(i);
        if (transport->capabilities & NET_CAP_ADDRESS) {
            check_transport(transport, port + 2 * checked++);
        }
    }
    net_transports_shutdown();
    printf("%d transports checked, %d checks failed\n", checked, failures);
    return checked && !failures ? 0 : 1;
}
