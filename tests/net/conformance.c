// Checks every built-in transport against doc/network-transports.md: those that join by address over
// the loopback interface, and those that join by code through a play server, if one is named.
// Usage: net_conformance [PORT [FAULTS [SERVER PASSWORD]]]
// The faults are given to the "fake" transport. Exits with 0 if all checks passed.

#include "core/time.h"
#include "net/link.h"
#ifdef NET_ONLINE_FAULTS
#include "netfault.h"
#endif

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
static const char *play_server = "";
static const char *server_password = "";
static const char *always_relay = "0";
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
    if (strcmp(key, "server") == 0) {
        return play_server;
    }
    if (strcmp(key, "password") == 0) {
        return server_password;
    }
    if (strcmp(key, "relay") == 0) {
        return always_relay;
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

// Waits for a listener to have its code, and returns whether it got one
static int code_of(const net_transport *transport, net_listener *listener, net_way *way)
{
    net_listener_status status;
    time_millis start = real_millis();
    do {
        tick(transport);
        transport->listener_status(listener, &status);
    } while (status.state == NET_CONNECTING && real_millis() - start < PATIENCE_MILLIS);
    return status.state == NET_OPEN && status.num_ways == 1 && transport->listener_way(listener, 0, way) &&
        way->kind == NET_WAY_CODE && strlen(way->text) == 7 && way->text[3] == '-';
}

static void show_route(net_link *link, net_route expected)
{
    net_link_status status;
    net_link_get_status(link, &status);
    printf("%s: %s, round trip %d ms\n", transport_id, status.detail, status.round_trip_millis);
    check(expected == NET_ROUTE_UNKNOWN ? status.route != NET_ROUTE_UNKNOWN : status.route == expected,
        "the way is of the expected kind");
}

static void check_rejoin(const net_transport *transport, net_listener *listener, const char *code)
{
    pair p;
    if (!connect_pair(transport, listener, code, &p)) {
        return;
    }
    net_options options = { option, 0 };
    net_end error = NET_END_NONE;
    net_link *again = transport->reconnect(p.guest, &options, &error);
    if (check(again != 0, "reconnect returns a link")) {
        net_link_close(p.guest);
        net_link *host = 0;
        time_millis start = real_millis();
        while (real_millis() - start < PATIENCE_MILLIS && state_of(again) != NET_CLOSED &&
            (!host || state_of(again) != NET_OPEN)) {
            tick(transport);
            if (!host) {
                host = net_listener_accept(listener);
            }
        }
        if (check(host && state_of(again) == NET_OPEN, "joins again without the code")) {
            pair next = { again, host };
            check_stream(transport, &next);
        }
        net_link_close(again);
        net_link_close(host);
    } else {
        net_link_close(p.guest);
    }
    net_link_close(p.host);
}

#ifdef NET_ONLINE_FAULTS
// Keeps a byte a millisecond or so going each way for a while. Returns how long the longest wait for
// one was, or -1 if the link ended. Stops early once the way is of the wanted kind
static int keep_talking(const net_transport *transport, pair *p, int millis, net_route wanted)
{
    static uint8_t sent[2], expected[2];
    static pair *talking;
    if (talking != p) {
        talking = p;
        memset(sent, 0, sizeof(sent));
        memset(expected, 0, sizeof(expected));
    }
    net_link *ends[2] = { p->guest, p->host };
    time_millis start = real_millis();
    time_millis heard[2] = { start, start };
    time_millis next = start;
    int longest = 0;
    int in_order = 1;
    while (real_millis() - start < (time_millis) millis) {
        tick(transport);
        time_millis now = real_millis();
        for (int from = 0; from < 2; from++) {
            if (now >= next && net_link_send(ends[from], &sent[from], 1) == 1) {
                sent[from]++;
            }
            uint8_t bytes[256];
            int count = net_link_receive(ends[!from], bytes, sizeof(bytes));
            if (count < 0) {
                return -1;
            }
            for (int i = 0; i < count; i++) {
                in_order &= bytes[i] == expected[from]++;
            }
            if (count) {
                heard[from] = now;
            }
            if ((int) (now - heard[from]) > longest) {
                longest = (int) (now - heard[from]);
            }
        }
        if (now >= next) {
            next = now + 20;
        }
        net_link_status status;
        net_link_get_status(p->guest, &status);
        if (wanted != NET_ROUTE_UNKNOWN && status.route == wanted && now - heard[0] < 100 && now - heard[1] < 100) {
            printf("%s: %s after %u ms\n", transport_id, status.detail, (unsigned) (now - start));
            break;
        }
    }
    check(in_order, "nothing is lost or out of order");
    return longest;
}

static void check_faults(const net_transport *transport, const char *server, const char *password)
{
    transport_id = transport->id;
    net_options options = { option, 0 };
    net_end error = NET_END_NONE;
    net_way way;
    play_server = server;
    server_password = password;
    netfault_server_port = atoi(strrchr(server, ':') + 1);
    time_set_millis(real_millis());
    net_listener *listener = transport->listen(&options, &error);
    if (!check(listener && code_of(transport, listener, &way), "listen")) {
        return;
    }
    server_password = "";
    pair p;

    netfault_loss = 15;
    if (connect_pair(transport, listener, way.text, &p)) {
        check_stream(transport, &p);
    }
    net_link_close(p.guest);
    net_link_close(p.host);
    netfault_loss = 0;

    if (connect_pair(transport, listener, way.text, &p)) {
        int gap = keep_talking(transport, &p, 3000, NET_ROUTE_UNKNOWN);
        check(gap >= 0 && gap < 1000, "talking");

        netfault_cut_direct = 1;
        gap = keep_talking(transport, &p, 30000, NET_ROUTE_RELAYED);
        printf("%s: longest wait %d ms\n", transport_id, gap);
        net_link_status status;
        net_link_get_status(p.guest, &status);
        check(gap >= 0 && gap < 12000 && status.route == NET_ROUTE_RELAYED, "with no direct way, goes through the server");

        netfault_cut_direct = 0;
        gap = keep_talking(transport, &p, 90000, NET_ROUTE_LOCAL);
        net_link_get_status(p.guest, &status);
        check(gap >= 0 && gap < 3000 && status.route != NET_ROUTE_RELAYED, "and back to a direct way once there is one");

        netfault_cut_all = 1;
        keep_talking(transport, &p, 10000, NET_ROUTE_UNKNOWN);
        netfault_cut_all = 0;
        time_millis back = real_millis();
        gap = keep_talking(transport, &p, 15000, NET_ROUTE_UNKNOWN);
        printf("%s: longest wait after the network came back %d ms\n", transport_id, gap);
        check(gap >= 0 && gap < 8000 && real_millis() - back >= 15000, "survives ten seconds without a network");

        netfault_cut_all = 1;
        time_millis start = real_millis();
        while (state_of(p.guest) != NET_CLOSED && real_millis() - start < 90000) {
            tick(transport);
        }
        unsigned took = (unsigned) (real_millis() - start);
        printf("%s: given up after %u ms\n", transport_id, took);
        check(end_of(p.guest) == NET_END_SILENT && took > 30000, "a network that stays away ends the link as silent");
        netfault_cut_all = 0;
    }
    net_link_close(p.guest);
    net_link_close(p.host);
    net_listener_close(listener);
}
#endif

static void check_code_transport(const net_transport *transport, const char *server, const char *password)
{
    transport_id = transport->id;
    check(transport->api_version == NET_TRANSPORT_API, "built for this interface");
    net_options options = { option, 0 };
    net_end error = NET_END_NONE;
    net_way way;
    net_listener_status status;

    play_server = server;
    server_password = "not the password";
    time_set_millis(real_millis());
    net_listener *listener = transport->listen(&options, &error);
    if (check(listener != 0, "listen with a wrong password")) {
        check(!code_of(transport, listener, &way), "which gets no code");
        transport->listener_status(listener, &status);
        check(status.state == NET_CLOSED && status.end == NET_END_SERVER_REFUSED, "the server refuses");
        net_listener_close(listener);
    }

    server_password = password;
    listener = transport->listen(&options, &error);
    if (!check(listener != 0, "listen") || !check(code_of(transport, listener, &way), "the listener has a code")) {
        net_listener_close(listener);
        return;
    }
    check(!net_listener_accept(listener), "nobody to accept yet");
    server_password = "";

    // typed as people type it
    char typed[16];
    snprintf(typed, sizeof(typed), " %c%c%c%c%c%c ", way.text[0], way.text[1], way.text[2], way.text[4],
        way.text[5], way.text[6]);
    for (char *c = typed; *c; c++) {
        if (*c >= 'A' && *c <= 'Z') {
            *c += 'a' - 'A';
        }
    }
    pair p;
    if (connect_pair(transport, listener, typed, &p)) {
        show_route(p.guest, strcmp(always_relay, "1") ? NET_ROUTE_UNKNOWN : NET_ROUTE_RELAYED);
        check_stream(transport, &p);
    }
    net_link_close(p.guest);
    net_link_close(p.host);
    check_close(transport, listener, way.text);
    check_rejoin(transport, listener, way.text);

    char wrong[sizeof(way.text)], elsewhere[sizeof(way.text)];
    snprintf(wrong, sizeof(wrong), "%s", way.text);
    wrong[6] = wrong[6] == '2' ? '3' : '2';
    snprintf(elsewhere, sizeof(elsewhere), "%s", way.text);
    elsewhere[1] = elsewhere[1] == '2' ? '3' : '2';
    check_failure(transport, elsewhere, NET_END_NO_HOST, NET_END_NO_HOST, "a room nobody hosts");
    check_failure(transport, "ABC", NET_END_BAD_INPUT, NET_END_BAD_INPUT, "too short a code is bad input");
    check_failure(transport, "ABC-DEU", NET_END_BAD_INPUT, NET_END_BAD_INPUT, "a letter codes lack is bad input");
    play_server = "";
    check_failure(transport, way.text, NET_END_SERVER_UNSET, NET_END_SERVER_UNSET, "no server set");
    play_server = "127.0.0.1:9";
    check_failure(transport, way.text, NET_END_SERVER_SILENT, NET_END_SERVER_SILENT, "a server that is not there");
    play_server = server;

    // five wrong tries use a code up
    transport->listener_status(listener, &status);
    int changed = status.ways_changed;
    for (int i = 0; i < 5; i++) {
        check_failure(transport, wrong, NET_END_WRONG_CODE, NET_END_WRONG_CODE, "a wrong code");
    }
    net_way next;
    transport->listener_status(listener, &status);
    check(status.ways_changed != changed && code_of(transport, listener, &next) && strcmp(next.text, way.text),
        "after five wrong tries there is another code");
    check_failure(transport, way.text, NET_END_WRONG_CODE, NET_END_WRONG_CODE, "and the old one is wrong");
    if (connect_pair(transport, listener, next.text, &p)) {
        net_link_close(p.guest);
        net_link_close(p.host);
    }
    net_listener_close(listener);
    // lets the links finish saying goodbye
    for (time_millis start = real_millis(); real_millis() - start < 2000;) {
        tick(transport);
    }
    check_failure(transport, next.text, NET_END_NO_HOST, NET_END_NO_HOST, "nobody home once closed");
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
        } else if ((transport->capabilities & NET_CAP_CODE) && argc > 4) {
            checked++;
            check_code_transport(transport, argv[3], argv[4]);
            printf("%s: again, always relaying\n", transport->id);
            always_relay = "1";
            check_code_transport(transport, argv[3], argv[4]);
            always_relay = "0";
#ifdef NET_ONLINE_FAULTS
            printf("%s: again, over a bad network\n", transport->id);
            check_faults(transport, argv[3], argv[4]);
#endif
        }
    }
    net_transports_shutdown();
    printf("%d transports checked, %d checks failed\n", checked, failures);
    return checked && !failures ? 0 : 1;
}
