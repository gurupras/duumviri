#include "path.h"

#include "net/transport/online/bytes.h"

#include "juice.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

#define MARK 0xda // the first byte of every datagram: nothing STUN or TURN starts with
#define DATAGRAM_HEADER 4 // inside the seal: type, generation, flags, 0
#define FLAG_CURRENT 1 // the sender's stream goes this way

enum { DG_PROBE = 1, DG_PROBE_ACK, DG_PAYLOAD };

#define SESSIONS_EACH 3 // in use, being made, just replaced
#define SLOTS 24 // sessions over all links
#define QUEUE_LENGTH 1024
#define MAX_DATAGRAM 1500
#define MAX_REMOTE_CANDIDATES 32

#define PROBE_FAST_MILLIS 100
#define PROBE_SLOW_MILLIS 500
#define SILENT_MILLIS 3000 // then the way in use counts as dead
#define INTERRUPTED_MILLIS 1500
#define ATTEMPT_MILLIS 15000
#define ATTEMPT_PAUSE_MILLIS 2000
#define NEW_SESSION_MILLIS 1000 // at least, between sessions begun because the guest says so
#define RELAY_INSIDE_SERVER "192.0.2.1" // the address of every relay that has no port of its own
#define UPGRADE_FIRST_MILLIS 15000 // from a relayed way, a direct one is tried again
#define UPGRADE_MOST_MILLIS 60000
#define DESCRIBE_MILLIS 200
#define OLD_SESSION_MILLIS 3000

typedef enum { FOR_FIRST, FOR_SILENCE, FOR_UPGRADE } reason;

typedef struct {
    // written once before libjuice's thread sees it
    juice_agent_t *agent;
    uint32_t serial;
    // written by that thread, under the lock
    juice_state_t state;
    // the game thread's own
    paths *owner;
    uint8_t generation;
    reason why;
    int relay_only;
    int relayed;
    int local; // both ends on the same network
    int has_remote;
    int remote_done;
    char seen[MAX_REMOTE_CANDIDATES][JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
    int num_seen;
    uint64_t created, connected, last_ack, last_heard, next_probe, next_describe, destroy_at;
    int round_trip;
} session;

struct paths {
    paths_events events;
    int is_guest;
    int relay_only;
    char ip[64];
    uint16_t port;
    char user[64];
    char password[64];
    int has_server;
    session *current; // carries what we send
    session *next; // being made
    session *old; // replaced, still received from for a moment
    uint8_t generation;
    uint64_t now;
    uint64_t next_attempt;
    uint64_t next_upgrade;
    uint32_t upgrade_wait;
    uint64_t last_heard;
};

static session slots[SLOTS];
static uint32_t next_serial;

typedef struct {
    int slot;
    uint32_t serial;
    uint16_t size;
    uint8_t data[MAX_DATAGRAM];
} queued;

// what libjuice's thread hands to the game's; when full it drops, as a socket buffer does
static struct {
    queued *entries; // while any session exists
    int first;
    int count;
    int sessions;
#ifdef _WIN32
    SRWLOCK lock;
#else
    pthread_mutex_t lock;
#endif
} inbox = {
#ifdef _WIN32
    .lock = SRWLOCK_INIT
#else
    .lock = PTHREAD_MUTEX_INITIALIZER
#endif
};

static void lock(void)
{
#ifdef _WIN32
    AcquireSRWLockExclusive(&inbox.lock);
#else
    pthread_mutex_lock(&inbox.lock);
#endif
}

static void unlock(void)
{
#ifdef _WIN32
    ReleaseSRWLockExclusive(&inbox.lock);
#else
    pthread_mutex_unlock(&inbox.lock);
#endif
}

static void on_state(juice_agent_t *agent, juice_state_t state, void *user)
{
    lock();
    ((session *) user)->state = state;
    unlock();
}

static void on_receive(juice_agent_t *agent, const char *data, size_t size, void *user)
{
    session *s = user;
    if (size > MAX_DATAGRAM) {
        return;
    }
    lock();
    if (inbox.entries && inbox.count < QUEUE_LENGTH) {
        queued *q = &inbox.entries[(inbox.first + inbox.count++) % QUEUE_LENGTH];
        q->slot = (int) (s - slots);
        q->serial = s->serial;
        q->size = (uint16_t) size;
        memcpy(q->data, data, size);
    }
    unlock();
}

static juice_state_t state_of(const session *s)
{
    lock();
    juice_state_t state = s->state;
    unlock();
    return state;
}

static void destroy_session(session **which)
{
    session *s = *which;
    if (!s) {
        return;
    }
    *which = 0;
    juice_destroy(s->agent); // no callback comes after this
    s->agent = 0;
    s->owner = 0;
    lock();
    if (!--inbox.sessions) {
        free(inbox.entries);
        inbox.entries = 0;
        inbox.count = inbox.first = 0;
    }
    unlock();
}

static session *new_session(paths *p, uint8_t generation, reason why, int relay_only)
{
    session *s = 0;
    for (int i = 0; i < SLOTS && !s; i++) {
        if (!slots[i].agent) {
            s = &slots[i];
        }
    }
    if (!s) {
        return 0;
    }
    lock();
    if (!inbox.entries) {
        inbox.entries = malloc(QUEUE_LENGTH * sizeof(queued));
    }
    int ready = inbox.entries != 0;
    unlock();
    if (!ready) {
        return 0;
    }
    memset(s, 0, sizeof(*s));
    s->serial = ++next_serial;
    s->owner = p;
    s->generation = generation;
    s->why = why;
    s->relay_only = relay_only;
    s->created = p->now;
    s->round_trip = -1;
    juice_turn_server_t turn;
    memset(&turn, 0, sizeof(turn));
    turn.host = p->ip;
    turn.port = p->port;
    turn.username = p->user;
    turn.password = p->password;
    juice_config_t config;
    memset(&config, 0, sizeof(config));
    config.stun_server_host = p->ip;
    config.stun_server_port = p->port;
    config.turn_servers = &turn;
    config.turn_servers_count = 1;
    config.cb_state_changed = on_state;
    config.cb_recv = on_receive;
    config.user_ptr = s;
    lock();
    inbox.sessions++;
    unlock();
    s->agent = juice_create(&config);
    if (!s->agent) {
        lock();
        inbox.sessions--;
        unlock();
        return 0;
    }
    return s;
}

static void send_on(paths *p, session *s, int type, const uint8_t *data, size_t size)
{
    if (!s || !s->connected || size > PATH_MAX_PAYLOAD) {
        return;
    }
    juice_state_t state = state_of(s); // the other side may be ready first, or this way have failed
    if (state != JUICE_STATE_CONNECTED && state != JUICE_STATE_COMPLETED) {
        return;
    }
    uint8_t plain[DATAGRAM_HEADER + PATH_MAX_PAYLOAD];
    plain[0] = (uint8_t) type;
    plain[1] = s->generation;
    plain[2] = s == p->current ? FLAG_CURRENT : 0;
    plain[3] = 0;
    memcpy(plain + DATAGRAM_HEADER, data, size);
    uint8_t packet[1 + PATH_MAX_SEALED];
    packet[0] = MARK;
    size_t sealed = p->events.seal(p->events.context, plain, DATAGRAM_HEADER + size, packet + 1);
    if (sealed) {
        juice_send(s->agent, (const char *) packet, 1 + sealed);
    }
}

void paths_send(paths *p, const uint8_t *data, size_t size)
{
    send_on(p, p->current, DG_PAYLOAD, data, size);
}

static void switch_to_next(paths *p)
{
    session *s = p->next;
    p->next = 0;
    destroy_session(&p->old);
    p->old = p->current;
    if (p->old) {
        p->old->destroy_at = p->now + OLD_SESSION_MILLIS;
    }
    p->current = s;
    s->next_probe = p->now; // tells the other side at once
    p->events.interrupted(p->events.context);
}

static void handle_datagram(paths *p, session *s, const uint8_t *packet, size_t size)
{
    if (size < 2 || packet[0] != MARK || size - 1 > PATH_MAX_SEALED) {
        return;
    }
    uint8_t plain[PATH_MAX_SEALED];
    size = p->events.open(p->events.context, packet + 1, size - 1, plain);
    if (size < DATAGRAM_HEADER || plain[1] != s->generation) {
        return;
    }
    if (s == p->current && s->last_heard && p->now - s->last_heard > INTERRUPTED_MILLIS) {
        p->events.interrupted(p->events.context);
    }
    s->last_heard = p->last_heard = p->now;
    int type = plain[0];
    const uint8_t *body = plain + DATAGRAM_HEADER;
    size -= DATAGRAM_HEADER;
    if (type == DG_PAYLOAD) {
        p->events.received(p->events.context, body, size);
    } else if (type == DG_PROBE && size >= 4) {
        // the guest decides which session carries the stream; the host follows
        if (!p->is_guest && s == p->next && (plain[2] & FLAG_CURRENT)) {
            switch_to_next(p);
        }
        send_on(p, s, DG_PROBE_ACK, body, 4);
    } else if (type == DG_PROBE_ACK && size >= 4) {
        s->last_ack = p->now;
        s->round_trip = (int) ((uint32_t) p->now - get32(body));
    }
}

// Hands what has arrived, for any link, to its owner
static void receive_all(void)
{
    static queued q;
    for (int i = 0; i < QUEUE_LENGTH; i++) {
        lock();
        if (!inbox.count) {
            unlock();
            return;
        }
        q = inbox.entries[inbox.first];
        inbox.first = (inbox.first + 1) % QUEUE_LENGTH;
        inbox.count--;
        unlock();
        session *s = &slots[q.slot];
        if (s->agent && s->serial == q.serial) {
            // it may arrive before the game has seen that the session connected
            if (!s->connected) {
                s->connected = s->owner->now;
            }
            handle_datagram(s->owner, s, q.data, q.size);
        }
    }
}

// What libjuice has chosen for a session, which it may still better while its checks run
static void look_at(paths *p, session *s)
{
    if (!s) {
        return;
    }
    juice_state_t state = state_of(s);
    if (state != JUICE_STATE_CONNECTED && state != JUICE_STATE_COMPLETED) {
        return;
    }
    char local[JUICE_MAX_CANDIDATE_SDP_STRING_LEN], remote[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
    if (juice_get_selected_candidates(s->agent, local, sizeof(local), remote, sizeof(remote))) {
        return;
    }
    if (!s->connected) {
        s->connected = p->now;
        s->next_probe = p->now;
    }
    s->relayed = strstr(local, "typ relay") || strstr(remote, "typ relay");
    s->local = strstr(local, "typ host") && strstr(remote, "typ host");
}

static void probe(paths *p, session *s)
{
    if (s && s->connected && p->now >= s->next_probe) {
        s->next_probe = p->now + (s == p->current && s->last_ack ? PROBE_SLOW_MILLIS : PROBE_FAST_MILLIS);
        uint8_t body[4];
        put32(body, (uint32_t) p->now);
        send_on(p, s, DG_PROBE, body, sizeof(body));
    }
}

// the next line of an SDP text, without its end
static const char *sdp_line(const char *text, char *line, size_t size)
{
    size_t length = strcspn(text, "\r\n");
    snprintf(line, size, "%.*s", (int) length, text);
    text += length;
    return text + strspn(text, "\r\n");
}

// Passes on the credentials of a session, then its relayed candidates, then the others, as far as
// they fit into one message
static void describe(paths *p, session *s)
{
    char all[JUICE_MAX_SDP_STRING_LEN];
    if (juice_get_local_description(s->agent, all, sizeof(all))) {
        return;
    }
    char out[PATH_MAX_SDP];
    size_t used = 0;
    int left_out = 0;
    out[0] = 0;
    for (int pass = 0; pass < 3; pass++) {
        char line[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
        for (const char *at = all; *at;) {
            at = sdp_line(at, line, sizeof(line));
            int candidate = !strncmp(line, "a=candidate:", 12);
            int relay = candidate && strstr(line, "typ relay");
            if ((pass == 0 && (candidate || !strcmp(line, "a=end-of-candidates"))) || (pass == 1 && !relay) ||
                (pass == 2 && (!candidate || relay || s->relay_only))) {
                continue;
            }
            size_t length = strlen(line);
            if (used + length + 24 > sizeof(out)) { // leaving room for the end mark
                left_out = 1;
                continue;
            }
            used += snprintf(out + used, sizeof(out) - used, "%s\n", line);
        }
    }
    if (!left_out && strstr(all, "a=end-of-candidates")) {
        snprintf(out + used, sizeof(out) - used, "a=end-of-candidates\n");
    }
    p->events.describe(p->events.context, s->generation, s->relay_only, out);
}

// Repeated until the session has settled, as the messages may be lost
static void describe_when_due(paths *p, session *s)
{
    if (!s || p->now < s->next_describe || p->now - s->created >= ATTEMPT_MILLIS ||
        (!p->is_guest && !s->has_remote)) {
        return;
    }
    juice_state_t state = state_of(s);
    if (state != JUICE_STATE_COMPLETED && state != JUICE_STATE_FAILED) {
        s->next_describe = p->now + DESCRIBE_MILLIS;
        describe(p, s);
    }
}

// Whether a candidate is a relay of the play server. The connection library also sends straight to
// the address of a remote relay, so anything else that claims to be one would learn ours.
static int is_server_relay(const paths *p, const char *line)
{
    char address[64];
    return strstr(line, "typ relay") && sscanf(line, "a=candidate:%*s %*s %*s %*s %63s", address) == 1 &&
        (!strcmp(address, RELAY_INSIDE_SERVER) || !strcmp(address, p->ip));
}

static void take_description(session *s, const char *text)
{
    char line[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
    if (!s->has_remote) {
        char credentials[600] = "";
        size_t used = 0;
        for (const char *at = text; *at;) {
            at = sdp_line(at, line, sizeof(line));
            if (!strncmp(line, "a=ice-ufrag:", 12) || !strncmp(line, "a=ice-pwd:", 10)) {
                used += snprintf(credentials + used, sizeof(credentials) - used, "%s\r\n", line);
                if (used >= sizeof(credentials)) {
                    return;
                }
            }
        }
        if (!used || juice_set_remote_description(s->agent, credentials)) {
            return;
        }
        s->has_remote = 1;
    }
    for (const char *at = text; *at && !s->remote_done;) {
        at = sdp_line(at, line, sizeof(line));
        if (!strncmp(line, "a=candidate:", 12)) {
            int known = 0;
            for (int i = 0; i < s->num_seen; i++) {
                known |= !strcmp(s->seen[i], line);
            }
            if (!known && s->num_seen < MAX_REMOTE_CANDIDATES && (!s->relay_only || is_server_relay(s->owner, line))) {
                snprintf(s->seen[s->num_seen++], sizeof(s->seen[0]), "%s", line);
                juice_add_remote_candidate(s->agent, line);
            }
        } else if (!strcmp(line, "a=end-of-candidates")) {
            s->remote_done = 1;
            juice_set_remote_gathering_done(s->agent);
        }
    }
}

void paths_take(paths *p, uint8_t generation, int relay_only, const char *sdp)
{
    session *s = p->next && p->next->generation == generation ? p->next :
        p->current && p->current->generation == generation ? p->current : 0;
    if (s) {
        take_description(s, sdp);
        return;
    }
    if (p->is_guest || !p->has_server) {
        return;
    }
    const session *newest = p->next ? p->next : p->current;
    if (newest && ((int8_t) (generation - newest->generation) <= 0 || p->now - newest->created < NEW_SESSION_MILLIS)) {
        return; // the description comes again
    }
    destroy_session(&p->next);
    p->next = new_session(p, generation, FOR_FIRST, relay_only || p->relay_only);
    if (p->next) {
        take_description(p->next, sdp); // before gathering: this side is the controlled one
        juice_gather_candidates(p->next->agent);
        p->next->next_describe = p->now;
    }
}

static void start_attempt(paths *p, reason why)
{
    destroy_session(&p->next);
    p->next = new_session(p, ++p->generation, why, p->relay_only);
    if (p->next) {
        char description[JUICE_MAX_SDP_STRING_LEN];
        juice_get_local_description(p->next->agent, description, sizeof(description)); // this side leads
        juice_gather_candidates(p->next->agent);
        p->next->next_describe = p->now;
    } else {
        p->next_attempt = p->now + ATTEMPT_PAUSE_MILLIS;
    }
}

static int is_silent(const paths *p, const session *s)
{
    uint64_t since = s->last_heard ? s->last_heard : s->connected;
    return state_of(s) == JUICE_STATE_FAILED || p->now - since > SILENT_MILLIS;
}

static void decide(paths *p)
{
    int dead = p->current && is_silent(p, p->current);
    session *s = p->next;
    if (s) {
        if (s->last_ack) {
            if (!p->current || dead || (p->current->relayed && !s->relayed)) {
                switch_to_next(p);
                dead = 0; // that was said of the one just replaced
            } else if (p->now - s->last_ack > 1000 || p->now - s->connected > 4000) {
                destroy_session(&p->next); // no better than what carries the stream
            }
        } else if (state_of(s) == JUICE_STATE_FAILED || p->now - s->created > ATTEMPT_MILLIS) {
            destroy_session(&p->next);
            p->next_attempt = p->now + ATTEMPT_PAUSE_MILLIS;
        }
    }
    if (p->next || p->now < p->next_attempt) {
        return;
    }
    if (!p->current) {
        start_attempt(p, FOR_FIRST);
    } else if (dead) {
        p->next_attempt = p->now + ATTEMPT_PAUSE_MILLIS;
        start_attempt(p, FOR_SILENCE);
    } else if (!p->current->relayed || p->relay_only) {
        p->upgrade_wait = UPGRADE_FIRST_MILLIS;
        p->next_upgrade = p->now + p->upgrade_wait;
    } else if (p->now >= p->next_upgrade) {
        p->next_upgrade = p->now + p->upgrade_wait;
        p->upgrade_wait = p->upgrade_wait * 2 > UPGRADE_MOST_MILLIS ? UPGRADE_MOST_MILLIS : p->upgrade_wait * 2;
        start_attempt(p, FOR_UPGRADE);
    }
}

paths *paths_create(int is_guest, int relay_only, uint64_t now, const paths_events *events)
{
    paths *p = calloc(1, sizeof(paths));
    if (p) {
        p->events = *events;
        p->is_guest = is_guest;
        p->now = now;
        p->relay_only = relay_only;
        p->upgrade_wait = UPGRADE_FIRST_MILLIS;
        juice_set_log_level(JUICE_LOG_LEVEL_ERROR);
    }
    return p;
}

void paths_destroy(paths *p)
{
    if (p) {
        destroy_session(&p->current);
        destroy_session(&p->next);
        destroy_session(&p->old);
        free(p);
    }
}

void paths_use_server(paths *p, const char *ip, uint16_t port, const char *user, const char *password)
{
    if (p->has_server && p->port == port && !strcmp(p->ip, ip) && !strcmp(p->user, user) &&
        !strcmp(p->password, password)) {
        return;
    }
    snprintf(p->ip, sizeof(p->ip), "%s", ip);
    p->port = port;
    snprintf(p->user, sizeof(p->user), "%s", user);
    snprintf(p->password, sizeof(p->password), "%s", password);
    p->has_server = 1;
    // one being made may count on what the server no longer knows; a way that works goes on
    destroy_session(&p->next);
    p->next_attempt = 0;
}

void paths_poll(paths *p, uint64_t now)
{
    p->now = now;
    receive_all();
    look_at(p, p->current);
    look_at(p, p->next);
    probe(p, p->current);
    probe(p, p->next);
    if (p->old && now >= p->old->destroy_at) {
        destroy_session(&p->old);
    }
    if (!p->has_server) {
        return;
    }
    describe_when_due(p, p->current);
    describe_when_due(p, p->next);
    if (p->is_guest) {
        decide(p);
    } else if (p->next && now - p->next->created > ATTEMPT_MILLIS) {
        destroy_session(&p->next);
    }
}

int paths_are_connected(const paths *p)
{
    return p->current != 0;
}

net_route paths_route(const paths *p)
{
    const session *s = p->current;
    return !s ? NET_ROUTE_UNKNOWN : s->relayed ? NET_ROUTE_RELAYED : s->local ? NET_ROUTE_LOCAL : NET_ROUTE_DIRECT;
}

int paths_round_trip(const paths *p)
{
    return p->current ? p->current->round_trip : -1;
}

uint64_t paths_last_heard(const paths *p)
{
    return p->last_heard;
}

int paths_are_troubled(const paths *p, uint64_t now)
{
    return !p->current || (p->current->last_heard && now - p->current->last_heard > INTERRUPTED_MILLIS);
}
