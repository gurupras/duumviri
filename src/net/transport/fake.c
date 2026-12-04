#include "net/link.h"

#include "core/time.h"
#include "translation/translation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// For tests only: "tcp" with the faults of a bad network put on top. Its "faults" setting is a list
// such as "seed=3,delay=40,chunk=100,every=5000,stall=900,connect=500,cut=300000,cuts=2":
//   seed      of the random sizes
//   delay     milliseconds before what has arrived is handed on
//   chunk     the most bytes sent or received at once, each time a random number up to it
//   every     with stall: once in so many milliseconds, nothing moves for a while
//   stall     how long for
//   connect   the least milliseconds that connecting takes
//   cut       a guest's link is lost without a word after receiving so many bytes,
//   cuts      and so many links are, in the time the game runs

#define HELD_SIZE (256 * 1024)
#define READ_SIZE 4096
#define MAX_PIECES 128

typedef struct {
    uint32_t seed;
    uint32_t delay;
    uint32_t chunk;
    uint32_t every;
    uint32_t stall;
    uint32_t connect;
    uint32_t cut;
    uint32_t cuts;
} fault_settings;

// what arrived at one time
typedef struct {
    size_t size;
    time_millis arrived;
} piece;

typedef struct {
    net_link link;
    net_link *real; // 0 once cut
    fault_settings faults;
    uint32_t random;
    time_millis made;
    int is_guest;
    int open; // connecting is over
    // received from the real link and not yet handed on
    uint8_t held[HELD_SIZE];
    size_t held_start;
    size_t held_size;
    piece pieces[MAX_PIECES];
    int first_piece;
    int num_pieces;
    int real_ended; // the real link has no more to give
    uint64_t received;
    net_end cut_end; // NET_END_NONE unless cut
} fake_link;

typedef struct {
    net_listener listener;
    net_listener *real;
    fault_settings faults;
    uint32_t accepted;
} fake_listener;

extern const net_transport net_transport_tcp;
extern const net_transport net_transport_fake;

static uint32_t cuts_made;

static int parse_faults(const char *text, fault_settings *faults)
{
    static const char *const NAMES[] = { "seed", "delay", "chunk", "every", "stall", "connect", "cut", "cuts" };
    uint32_t *values[] = { &faults->seed, &faults->delay, &faults->chunk, &faults->every, &faults->stall,
        &faults->connect, &faults->cut, &faults->cuts };
    memset(faults, 0, sizeof(*faults));
    while (*text) {
        size_t length = strcspn(text, "=");
        int found = -1;
        for (int i = 0; i < (int) (sizeof(NAMES) / sizeof(NAMES[0])); i++) {
            if (strlen(NAMES[i]) == length && strncmp(text, NAMES[i], length) == 0) {
                found = i;
            }
        }
        if (found < 0 || text[length] != '=') {
            return 0;
        }
        char *end;
        *values[found] = (uint32_t) strtoul(text + length + 1, &end, 10);
        if (end == text + length + 1 || (*end && *end != ',')) {
            return 0;
        }
        text = *end ? end + 1 : end;
    }
    return 1;
}

static uint32_t next_random(fake_link *link)
{
    link->random ^= link->random << 13;
    link->random ^= link->random >> 17;
    link->random ^= link->random << 5;
    return link->random;
}

static size_t random_size(fake_link *link, size_t size)
{
    if (link->faults.chunk) {
        size_t most = 1 + next_random(link) % link->faults.chunk;
        if (size > most) {
            return most;
        }
    }
    return size;
}

static net_link *wrap(net_link *real, const fault_settings *faults, int is_guest, uint32_t number)
{
    fake_link *link = calloc(1, sizeof(fake_link));
    if (!link) {
        net_link_close(real);
        return 0;
    }
    link->link.transport = &net_transport_fake;
    link->real = real;
    link->faults = *faults;
    link->random = (faults->seed + number + 1) * 2654435761u | 1;
    link->made = time_get_millis();
    link->is_guest = is_guest;
    return &link->link;
}

static int is_stalled(const fake_link *link)
{
    if (!link->faults.every || !link->faults.stall) {
        return 0;
    }
    uint32_t into = (time_get_millis() - link->made) % link->faults.every;
    return into + link->faults.stall >= link->faults.every;
}

// Moves what has arrived on the real link to where it is held back
static void take_in(fake_link *link)
{
    if (!link->real || link->real_ended || is_stalled(link)) {
        return;
    }
    while (link->num_pieces < MAX_PIECES && HELD_SIZE - link->held_size >= READ_SIZE) {
        uint8_t bytes[READ_SIZE];
        int received = net_link_receive(link->real, bytes, sizeof(bytes));
        if (received < 0) {
            link->real_ended = 1;
        }
        if (received <= 0) {
            return;
        }
        size_t at = (link->held_start + link->held_size) % HELD_SIZE;
        size_t first = HELD_SIZE - at < (size_t) received ? HELD_SIZE - at : (size_t) received;
        memcpy(link->held + at, bytes, first);
        memcpy(link->held, bytes + first, received - first);
        link->held_size += received;
        piece *p = &link->pieces[(link->first_piece + link->num_pieces) % MAX_PIECES];
        p->size = received;
        p->arrived = time_get_millis();
        link->num_pieces++;
    }
}

static void fake_status(net_link *base, net_link_status *status)
{
    fake_link *link = (fake_link *) base;
    memset(status, 0, sizeof(*status));
    status->round_trip_millis = -1;
    status->stage = NET_STAGE_DONE;
    snprintf(status->detail, sizeof(status->detail), "a link for tests, with faults");
    if (link->cut_end != NET_END_NONE) {
        status->state = NET_CLOSED;
        status->end = link->cut_end;
        return;
    }
    net_link_status real;
    net_link_get_status(link->real, &real);
    if (!link->open) {
        uint32_t since = time_get_millis() - link->made;
        if (real.state == NET_CONNECTING || (link->is_guest && since < link->faults.connect)) {
            status->state = NET_CONNECTING;
            status->stage = NET_STAGE_HOST;
            status->stage_millis = since;
            return;
        }
        link->open = 1;
    }
    take_in(link);
    // the end is only heard of after what came before it
    if (link->real_ended && !link->num_pieces) {
        net_link_get_status(link->real, &real);
        status->state = NET_CLOSED;
        status->end = real.end;
    } else {
        status->state = NET_OPEN;
    }
}

static int fake_send(net_link *base, const void *data, size_t size)
{
    fake_link *link = (fake_link *) base;
    net_link_status status;
    fake_status(base, &status);
    if (status.state == NET_CLOSED) {
        return -1;
    }
    if (status.state == NET_CONNECTING || link->real_ended || is_stalled(link)) {
        return 0;
    }
    int sent = net_link_send(link->real, data, random_size(link, size));
    // a failure shows once what is held has been handed on
    return sent < 0 ? 0 : sent;
}

static int fake_receive(net_link *base, void *data, size_t size)
{
    fake_link *link = (fake_link *) base;
    net_link_status status;
    fake_status(base, &status);
    if (status.state == NET_CONNECTING) {
        return 0;
    }
    if (link->cut_end != NET_END_NONE || (link->real_ended && !link->num_pieces)) {
        return -1;
    }
    if (!link->num_pieces || is_stalled(link)) {
        return 0;
    }
    piece *p = &link->pieces[link->first_piece];
    if (time_get_millis() - p->arrived < link->faults.delay) {
        return 0;
    }
    size_t count = random_size(link, size < p->size ? size : p->size);
    size_t first = HELD_SIZE - link->held_start < count ? HELD_SIZE - link->held_start : count;
    memcpy(data, link->held + link->held_start, first);
    memcpy((uint8_t *) data + first, link->held, count - first);
    link->held_start = (link->held_start + count) % HELD_SIZE;
    link->held_size -= count;
    p->size -= count;
    if (!p->size) {
        link->first_piece = (link->first_piece + 1) % MAX_PIECES;
        link->num_pieces--;
    }
    link->received += count;
    if (link->is_guest && link->faults.cut && link->received >= link->faults.cut &&
        cuts_made < link->faults.cuts) {
        cuts_made++;
        link->cut_end = NET_END_SILENT;
        link->num_pieces = 0;
        net_link_close(link->real);
        link->real = 0;
    }
    return (int) count;
}

static void fake_close(net_link *base)
{
    fake_link *link = (fake_link *) base;
    net_link_close(link->real);
    free(link);
}

static net_link *fake_connect(const char *target, const net_options *options, net_end *error)
{
    static uint32_t made;
    fault_settings faults;
    if (!parse_faults(options->get(options->context, "faults"), &faults)) {
        *error = NET_END_BAD_INPUT;
        return 0;
    }
    net_link *real = net_transport_tcp.connect(target, options, error);
    if (!real) {
        return 0;
    }
    net_link *link = wrap(real, &faults, 1, made++);
    if (!link) {
        *error = NET_END_LOCAL;
    }
    return link;
}

static net_listener *fake_listen(const net_options *options, net_end *error)
{
    fault_settings faults;
    if (!parse_faults(options->get(options->context, "faults"), &faults)) {
        *error = NET_END_BAD_INPUT;
        return 0;
    }
    fake_listener *listener = calloc(1, sizeof(fake_listener));
    if (!listener) {
        *error = NET_END_LOCAL;
        return 0;
    }
    listener->real = net_transport_tcp.listen(options, error);
    if (!listener->real) {
        free(listener);
        return 0;
    }
    listener->listener.transport = &net_transport_fake;
    listener->faults = faults;
    return &listener->listener;
}

static void fake_listener_status(net_listener *base, net_listener_status *status)
{
    fake_listener *listener = (fake_listener *) base;
    listener->real->transport->listener_status(listener->real, status);
}

static int fake_listener_way(net_listener *base, int index, net_way *way)
{
    fake_listener *listener = (fake_listener *) base;
    return listener->real->transport->listener_way(listener->real, index, way);
}

static net_link *fake_accept(net_listener *base)
{
    fake_listener *listener = (fake_listener *) base;
    net_link *real = net_listener_accept(listener->real);
    return real ? wrap(real, &listener->faults, 0, listener->accepted++) : 0;
}

static void fake_listener_close(net_listener *base)
{
    fake_listener *listener = (fake_listener *) base;
    net_listener_close(listener->real);
    free(listener);
}

static const net_field FIELDS[] = {
    { "port", TR_COOP_FIELD_PORT, 0, NET_FIELD_TEXT, "7733", NET_TARGET_MAX - 1,
        NET_FIELD_ADVANCED | NET_FIELD_HOSTING },
    { "faults", TR_COOP_FIELD_FAULTS, 0, NET_FIELD_TEXT, "", NET_TARGET_MAX - 1, NET_FIELD_ADVANCED },
};

const net_transport net_transport_fake = {
    .api_version = NET_TRANSPORT_API,
    .id = "fake",
    .name = TR_COOP_TRANSPORT_FAKE,
    .capabilities = NET_CAP_ADDRESS,
    .fields = FIELDS,
    .num_fields = sizeof(FIELDS) / sizeof(FIELDS[0]),
    .listen = fake_listen,
    .listener_status = fake_listener_status,
    .listener_way = fake_listener_way,
    .accept = fake_accept,
    .listener_close = fake_listener_close,
    .connect = fake_connect,
    .status = fake_status,
    .send = fake_send,
    .receive = fake_receive,
    .close = fake_close,
};
