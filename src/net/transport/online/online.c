#include "net/link.h"

#include "net/transport/online/bytes.h"
#include "net/transport/online/code.h"
#include "net/transport/online/pake.h"
#include "net/transport/online/path.h"
#include "net/transport/online/random.h"
#include "net/transport/online/seal.h"
#include "net/transport/online/service.h"
#include "translation/translation.h"

#include "ikcp.h"
#include "monocypher.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

/**
 * Playing over the internet with a short code.
 *
 * The host takes a room on a play server and shows a code. The guest enters the room, and the two
 * games turn the code's secret part into keys, the server passing their messages on without being
 * able to read what is sealed. Then they open a way to each other (path.h), and over its datagrams
 * KCP makes the stream co-op needs.
 *
 * Messages through the server start with their type and the 16 byte session the guest chose:
 *
 *   HELLO      guest: version, flags (1: joining again), share[32], and joining again: which token[8]
 *   SHARE      host: share[32]
 *   CONFIRM_G  guest: tag[32], sealed: flags (1: relay only)
 *   CONFIRM_H  host: tag[32], sealed: flags
 *   SEALED     either: sealed: kind, and for a description: generation, flags, SDP text
 *   REJECT     host: why
 */

#define VERSION 1

#define SESSION_SIZE PAKE_SESSION_ID_SIZE
#define HEADER_SIZE (1 + SESSION_SIZE)
#define TOKEN_ID_SIZE 8

#define MAX_PENDING 8 // guests who are proving the code, or failed to just now
#define CODE_CHECK_MILLIS 5000 // after a wrong code, until another one is looked at
#define EXCHANGE_MILLIS 1000 // between two exchanges begun for one guest
#define WRONG_TRIES_PER_CODE 5
#define CODES_PER_HOSTING 3
#define KEPT_TOKENS 4

#define RESEND_MILLIS 500
#define ADMIT_MILLIS 500
#define RENEW_MILLIS 1000
#define PENDING_MILLIS 10000 // for a guest to prove the code
#define ANSWER_MILLIS 15000 // for the host to answer
#define PATH_MILLIS 45000 // for a first way to the other game
#define SILENT_MILLIS 60000 // well past co-op's own limit, which comes first
#define LINGER_MILLIS 5000
#define BYE_MILLIS 100
#define BYE_COUNT 3
#define SHUTDOWN_MILLIS 1000
// the most one look counts for, so that a game that stalls does not by itself give a link up
#define MAX_COUNTED_MILLIS 500

#define STREAM_MTU 1200
#define STREAM_WINDOW 128
#define STREAM_MAX_WAITING 220 // segments not yet delivered: about 256 KB
#define STREAM_MAX_SEND 64000 // at a time, which KCP can split
#define STREAM_SEGMENT (STREAM_MTU - 24)

enum { MSG_HELLO = 1, MSG_SHARE, MSG_CONFIRM_G, MSG_CONFIRM_H, MSG_SEALED, MSG_REJECT };
enum { SEALED_RENEW = 1, SEALED_DESCRIPTION };
enum { REJECT_WRONG_CODE = 1, REJECT_USED_UP, REJECT_BUSY, REJECT_VERSION };
enum { PAYLOAD_STREAM = 1, PAYLOAD_BYE };

#define HELLO_FLAG_AGAIN 1
#define SETTING_RELAY_ONLY 1

typedef enum {
    PHASE_SERVER, // guest: getting into the room
    PHASE_HELLO, // guest: waiting for the host's share
    PHASE_CONFIRM, // waiting for the other side's tag
    PHASE_JOINED, // the code is proven
    PHASE_REJECTED // host: kept a while to say so again
} link_phase;

typedef struct online_link online_link;
typedef struct online_listener online_listener;

struct online_listener {
    net_listener listener;
    online_listener *next;
    play_service *service;
    int closed; // by the game; it lives on while links need the server
    int links;
    int relay_only;
    char secret[CODE_SECRET_SIZE];
    int room; // -1 before there is one
    int wrong_tries;
    int codes;
    int ways_changed;
    uint64_t next_check; // of a code
    // guests who tried a wrong code: each gets one try, and must enter the room anew for another
    uint32_t spent[WRONG_TRIES_PER_CODE * CODES_PER_HOSTING];
    int num_spent;
    uint8_t tokens[KEPT_TOKENS][PAKE_REJOIN_SIZE]; // of guests who may join again
    int num_tokens;
    int next_token;
};

struct online_link {
    net_link link;
    online_link *next;
    int is_guest;
    online_listener *host; // a host's links
    play_service *service; // a guest's own
    int room;
    link_phase phase;
    int again; // joins again, with a token instead of the code
    int handed; // the game has it
    int dead; // to be freed
    net_end end;
    int drained;
    int opened; // there has been a way
    uint8_t session[SESSION_SIZE];
    uint8_t secret[PAKE_REJOIN_SIZE];
    size_t secret_size;
    uint8_t token[PAKE_REJOIN_SIZE]; // for joining again, once joined
    pake_exchange exchange;
    seal_channel channel;
    uint8_t share[PAKE_SHARE_SIZE];
    uint8_t tag[PAKE_TAG_SIZE];
    uint32_t member; // host: the guest's number on the server
    uint64_t began; // host: when this exchange did
    int relay_only; // asked for here
    paths *paths;
    ikcpcb *stream;
    uint8_t in[STREAM_MTU];
    size_t in_start;
    size_t in_size;
    int admitted;
    char user[SERVICE_USER_SIZE];
    char password[SERVICE_PASSWORD_SIZE];
    uint64_t next_send;
    uint64_t next_admit;
    uint64_t next_renew;
    uint64_t looked;
    net_stage stage;
    uint32_t waited; // in this stage, or for a joined open link: without hearing the other side
    uint64_t heard;
    int closing; // closed by the game, delivering what it took
    uint64_t close_by;
    int byes;
    uint64_t next_bye;
};

static online_link *links;
static online_listener *listeners;
static uint64_t now;

extern const net_transport net_transport_online;

static uint64_t clock_millis(void)
{
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t) t.tv_sec * 1000 + t.tv_nsec / 1000000;
#endif
}

static void pause_millis(int millis)
{
#ifdef _WIN32
    Sleep(millis);
#else
    struct timespec t = { 0, millis * 1000000L };
    nanosleep(&t, 0);
#endif
}

static play_service *service_of(const online_link *link)
{
    return link->is_guest ? link->service : link->host->service;
}

// Stops everything but what is needed to read what has arrived
static void stop_paths(online_link *link)
{
    paths_destroy(link->paths);
    link->paths = 0;
}

static void end_link(online_link *link, net_end end)
{
    if (link->end == NET_END_NONE) {
        link->end = end;
        if (!link->closing) {
            stop_paths(link);
        }
    }
}

// messages through the server

static void send_message(online_link *link, int type, const uint8_t *body, size_t size)
{
    uint8_t message[SERVICE_MAX_FORWARD];
    if (!service_of(link) || HEADER_SIZE + size > sizeof(message)) {
        return;
    }
    message[0] = (uint8_t) type;
    memcpy(message + 1, link->session, SESSION_SIZE);
    memcpy(message + HEADER_SIZE, body, size);
    play_service_forward(service_of(link), link->is_guest ? 0 : link->member, message, HEADER_SIZE + size);
}

static void send_sealed(online_link *link, const uint8_t *data, size_t size)
{
    uint8_t body[SERVICE_MAX_FORWARD];
    if (size + SEAL_OVERHEAD > sizeof(body)) {
        return;
    }
    size_t sealed = seal_datagram(&link->channel, body, data, size);
    send_message(link, MSG_SEALED, body, sealed);
}

static void send_hello(online_link *link)
{
    uint8_t body[2 + PAKE_SHARE_SIZE + TOKEN_ID_SIZE];
    body[0] = VERSION;
    body[1] = link->again ? HELLO_FLAG_AGAIN : 0;
    memcpy(body + 2, link->share, PAKE_SHARE_SIZE);
    if (link->again) {
        crypto_blake2b(body + 2 + PAKE_SHARE_SIZE, TOKEN_ID_SIZE, link->secret, link->secret_size);
    }
    send_message(link, MSG_HELLO, body, link->again ? sizeof(body) : 2 + PAKE_SHARE_SIZE);
}

static void send_confirm(online_link *link)
{
    uint8_t body[PAKE_TAG_SIZE + 1 + SEAL_OVERHEAD];
    uint8_t settings = link->relay_only ? SETTING_RELAY_ONLY : 0;
    memcpy(body, link->tag, PAKE_TAG_SIZE);
    size_t sealed = seal_datagram(&link->channel, body + PAKE_TAG_SIZE, &settings, 1);
    send_message(link, link->is_guest ? MSG_CONFIRM_G : MSG_CONFIRM_H, body, PAKE_TAG_SIZE + sealed);
}

static void send_reject(play_service *service, uint32_t member, const uint8_t *session, int why)
{
    uint8_t message[HEADER_SIZE + 1];
    message[0] = MSG_REJECT;
    memcpy(message + 1, session, SESSION_SIZE);
    message[HEADER_SIZE] = (uint8_t) why;
    play_service_forward(service, member, message, sizeof(message));
}

// the ways and the stream over them

static size_t on_seal(void *context, const uint8_t *data, size_t size, uint8_t *out)
{
    online_link *link = context;
    return size + SEAL_OVERHEAD <= PATH_MAX_SEALED ? seal_datagram(&link->channel, out, data, size) : 0;
}

static size_t on_open(void *context, const uint8_t *data, size_t size, uint8_t *out)
{
    online_link *link = context;
    size_t opened = 0;
    if (size > PATH_MAX_SEALED || !seal_open(&link->channel, out, data, size, &opened)) {
        return 0;
    }
    return opened;
}

static void on_describe(void *context, uint8_t generation, int relay_only, const char *sdp)
{
    uint8_t data[3 + PATH_MAX_SDP];
    size_t length = strlen(sdp);
    if (length >= PATH_MAX_SDP) {
        return;
    }
    data[0] = SEALED_DESCRIPTION;
    data[1] = generation;
    data[2] = relay_only ? SETTING_RELAY_ONLY : 0;
    memcpy(data + 3, sdp, length);
    send_sealed(context, data, 3 + length);
}

static void on_received(void *context, const uint8_t *data, size_t size)
{
    online_link *link = context;
    if (size < 1 || link->end != NET_END_NONE) {
        return;
    }
    if (data[0] == PAYLOAD_STREAM) {
        ikcp_input(link->stream, (const char *) data + 1, (long) (size - 1));
    } else if (data[0] == PAYLOAD_BYE) {
        // sent once all before it was delivered; the ways are stopped on the next look
        link->end = NET_END_PEER;
    }
}

// After a gap KCP has backed off, and would wait seconds before sending again what was lost
static void on_interrupted(void *context)
{
    online_link *link = context;
    ikcpcb *stream = link->stream;
    for (struct IQUEUEHEAD *at = stream->snd_buf.next; at != &stream->snd_buf; at = at->next) {
        struct IKCPSEG *segment = iqueue_entry(at, struct IKCPSEG, node);
        if (segment->xmit) {
            segment->rto = stream->rx_rto;
            segment->resendts = stream->current;
        }
    }
}

static int stream_output(const char *data, int size, ikcpcb *stream, void *user)
{
    online_link *link = user;
    uint8_t payload[1 + STREAM_MTU];
    if (link->paths && size > 0 && size <= STREAM_MTU) {
        payload[0] = PAYLOAD_STREAM;
        memcpy(payload + 1, data, size);
        paths_send(link->paths, payload, 1 + size);
    }
    return 0;
}

static void use_server(online_link *link)
{
    if (link->paths && link->admitted) {
        play_service *service = service_of(link);
        paths_use_server(link->paths, play_service_ip(service), play_service_port(service),
            link->user, link->password);
    }
}

// The code is proven: sets up the ways and the stream
static void join(online_link *link, int peer_settings)
{
    paths_events events = { link, on_seal, on_open, on_describe, on_received, on_interrupted };
    int relay_only = link->relay_only || (peer_settings & SETTING_RELAY_ONLY);
    link->phase = PHASE_JOINED;
    link->waited = 0;
    link->stream = ikcp_create(get32(link->session), link);
    link->paths = paths_create(link->is_guest, relay_only, now, &events);
    if (!link->stream || !link->paths) {
        end_link(link, NET_END_LOCAL);
        return;
    }
    ikcp_setoutput(link->stream, stream_output);
    ikcp_nodelay(link->stream, 1, 10, 2, 1);
    ikcp_wndsize(link->stream, STREAM_WINDOW, STREAM_WINDOW);
    ikcp_setmtu(link->stream, STREAM_MTU);
    link->stream->stream = 1;
    link->stream->dead_link = 0x7fffffff; // silence is judged here, not by KCP
    use_server(link);
}

// links

static online_link *new_link(int is_guest)
{
    online_link *link = calloc(1, sizeof(online_link));
    if (link) {
        link->link.transport = &net_transport_online;
        link->is_guest = is_guest;
        link->looked = now;
        link->next = links;
        links = link;
    }
    return link;
}

static void free_listener(online_listener *listener)
{
    online_listener **at = &listeners;
    while (*at && *at != listener) {
        at = &(*at)->next;
    }
    if (*at) {
        *at = listener->next;
    }
    play_service_close(listener->service);
    crypto_wipe(listener, sizeof(*listener));
    free(listener);
}

static void free_link(online_link *link)
{
    online_link **at = &links;
    while (*at && *at != link) {
        at = &(*at)->next;
    }
    if (*at) {
        *at = link->next;
    }
    stop_paths(link);
    if (link->stream) {
        ikcp_release(link->stream);
    }
    if (link->is_guest) {
        play_service_close(link->service);
    } else {
        link->host->links--;
    }
    crypto_wipe(link, sizeof(*link));
    free(link);
}

static online_link *find_host_link(const online_listener *listener, const uint8_t *session)
{
    for (online_link *link = links; link; link = link->next) {
        if (!link->is_guest && !link->dead && link->host == listener &&
            !memcmp(link->session, session, SESSION_SIZE)) {
            return link;
        }
    }
    return 0;
}

static int num_pending(const online_listener *listener)
{
    int count = 0;
    for (online_link *link = links; link; link = link->next) {
        count += !link->is_guest && !link->dead && link->host == listener &&
            (link->phase == PHASE_CONFIRM || link->phase == PHASE_REJECTED);
    }
    return count;
}

// The exchange a guest has going or has just failed, as there is at most one for each
static online_link *find_pending_link(const online_listener *listener, uint32_t member)
{
    for (online_link *link = links; link; link = link->next) {
        if (!link->is_guest && !link->dead && link->host == listener && link->member == member &&
            (link->phase == PHASE_CONFIRM || link->phase == PHASE_REJECTED)) {
            return link;
        }
    }
    return 0;
}

static int is_used_up(const online_listener *listener)
{
    return listener->codes >= CODES_PER_HOSTING && listener->wrong_tries >= WRONG_TRIES_PER_CODE;
}

// A wrong try at the code, after enough of which there is another one, and after enough of those none
static void count_wrong_try(online_listener *listener)
{
    if (is_used_up(listener) || ++listener->wrong_tries < WRONG_TRIES_PER_CODE) {
        return;
    }
    for (online_link *link = links; link; link = link->next) {
        if (!link->is_guest && link->host == listener && link->phase == PHASE_CONFIRM && !link->again) {
            link->dead = 1;
        }
    }
    listener->ways_changed++;
    if (listener->codes < CODES_PER_HOSTING && code_new_secret(listener->secret)) {
        listener->codes++;
        listener->wrong_tries = 0;
    }
}

static int is_spent(const online_listener *listener, uint32_t member)
{
    for (int i = 0; i < listener->num_spent; i++) {
        if (listener->spent[i] == member) {
            return 1;
        }
    }
    return 0;
}

static void spend(online_listener *listener, uint32_t member)
{
    if (listener->num_spent < WRONG_TRIES_PER_CODE * CODES_PER_HOSTING && !is_spent(listener, member)) {
        listener->spent[listener->num_spent++] = member;
    }
}

static void keep_token(online_listener *listener, const uint8_t *token)
{
    memcpy(listener->tokens[listener->next_token], token, PAKE_REJOIN_SIZE);
    listener->next_token = (listener->next_token + 1) % KEPT_TOKENS;
    if (listener->num_tokens < KEPT_TOKENS) {
        listener->num_tokens++;
    }
}

static const uint8_t *find_token(const online_listener *listener, const uint8_t *id)
{
    for (int i = 0; i < listener->num_tokens; i++) {
        uint8_t other[TOKEN_ID_SIZE];
        crypto_blake2b(other, TOKEN_ID_SIZE, listener->tokens[i], PAKE_REJOIN_SIZE);
        if (!memcmp(other, id, TOKEN_ID_SIZE)) {
            return listener->tokens[i];
        }
    }
    return 0;
}

// what the host hears

static void host_hello(online_listener *listener, uint32_t member, const uint8_t *session,
    const uint8_t *body, size_t size)
{
    if (size < 2 + PAKE_SHARE_SIZE) {
        return;
    }
    if (body[0] != VERSION) {
        send_reject(listener->service, member, session, REJECT_VERSION);
        return;
    }
    online_link *link = find_host_link(listener, session);
    if (link) {
        // nothing proves who says hello, so it moves only a link that has proven nothing either
        if (link->phase == PHASE_CONFIRM) {
            link->member = member;
            send_message(link, MSG_SHARE, link->share, PAKE_SHARE_SIZE);
        }
        return;
    }
    if (listener->closed) {
        return;
    }
    int again = body[1] & HELLO_FLAG_AGAIN;
    const void *secret = listener->secret;
    size_t secret_size = CODE_SECRET_SIZE - 1;
    if (again) {
        secret = size >= 2 + PAKE_SHARE_SIZE + TOKEN_ID_SIZE ? find_token(listener, body + 2 + PAKE_SHARE_SIZE) : 0;
        secret_size = PAKE_REJOIN_SIZE;
        if (!secret) {
            send_reject(listener->service, member, session, REJECT_WRONG_CODE);
            return;
        }
    } else if (is_used_up(listener)) {
        send_reject(listener->service, member, session, REJECT_USED_UP);
        return;
    } else if (is_spent(listener, member)) {
        send_reject(listener->service, member, session, REJECT_WRONG_CODE);
        return;
    }
    // each exchange costs work, so a guest cannot keep beginning new ones; an ignored one asks again
    online_link *earlier = find_pending_link(listener, member);
    if (earlier) {
        if (now - earlier->began < EXCHANGE_MILLIS) {
            return;
        }
        earlier->dead = 1;
    }
    if (num_pending(listener) >= MAX_PENDING || !(link = new_link(0))) {
        send_reject(listener->service, member, session, REJECT_BUSY);
        return;
    }
    link->host = listener;
    listener->links++;
    link->member = member;
    link->again = again;
    link->relay_only = listener->relay_only;
    link->phase = PHASE_CONFIRM;
    link->began = now;
    memcpy(link->session, session, SESSION_SIZE);
    pake_keys keys;
    if (!pake_start(&link->exchange, PAKE_HOST, secret, secret_size, session, VERSION, link->share) ||
        !pake_finish(&link->exchange, body + 2, &keys)) {
        pake_clear(&link->exchange);
        link->phase = PHASE_REJECTED; // kept, so that it counts
        return;
    }
    seal_init(&link->channel, &keys);
    memcpy(link->token, keys.rejoin, PAKE_REJOIN_SIZE);
    crypto_wipe(&keys, sizeof(keys));
    send_message(link, MSG_SHARE, link->share, PAKE_SHARE_SIZE);
}

static void admit(online_link *link)
{
    link->next_admit = now + ADMIT_MILLIS;
    play_service_admit(link->host->service, link->member);
}

static void host_confirm(online_link *link, uint32_t member, const uint8_t *body, size_t size)
{
    if (size != PAKE_TAG_SIZE + 1 + SEAL_OVERHEAD) {
        return;
    }
    uint8_t settings;
    size_t opened = 0;
    if (link->phase == PHASE_CONFIRM) {
        // too soon after a wrong code: not looked at, and the guest asks again
        if (!link->again && (now < link->host->next_check || is_spent(link->host, member))) {
            return;
        }
        if (!pake_check_tag(&link->exchange, body)) {
            if (!link->again) {
                link->host->next_check = now + CODE_CHECK_MILLIS;
                spend(link->host, member);
                count_wrong_try(link->host);
            }
            link->member = member;
            link->phase = PHASE_REJECTED;
            link->dead = 0; // to answer again, should the answer get lost
            link->waited = 0;
            send_reject(link->host->service, member, link->session,
                !link->again && is_used_up(link->host) ? REJECT_USED_UP : REJECT_WRONG_CODE);
            return;
        }
        if (!seal_open(&link->channel, &settings, body + PAKE_TAG_SIZE, size - PAKE_TAG_SIZE, &opened) ||
            !pake_make_tag(&link->exchange, link->tag)) {
            link->dead = 1;
            return;
        }
        pake_clear(&link->exchange);
        keep_token(link->host, link->token);
        link->member = member;
        join(link, settings);
        send_confirm(link);
        admit(link);
    } else if (link->phase == PHASE_JOINED && link->end == NET_END_NONE &&
        seal_open(&link->channel, &settings, body + PAKE_TAG_SIZE, size - PAKE_TAG_SIZE, &opened)) {
        link->member = member;
        send_confirm(link);
    } else if (link->phase == PHASE_REJECTED) {
        send_reject(link->host->service, member, link->session, REJECT_WRONG_CODE);
    }
}

// what either side hears once joined
static void take_sealed(online_link *link, uint32_t member, const uint8_t *body, size_t size)
{
    uint8_t data[SERVICE_MAX_FORWARD];
    size_t opened = 0;
    if (link->phase != PHASE_JOINED || !link->paths || size > sizeof(data) ||
        !seal_open(&link->channel, data, body, size, &opened) || !opened) {
        return;
    }
    if (!link->is_guest) {
        if (member != link->member) {
            link->member = member;
            link->admitted = 0;
        }
        if (data[0] == SEALED_RENEW && now >= link->next_admit) {
            admit(link);
        }
    }
    if (data[0] == SEALED_DESCRIPTION && opened > 3 && opened - 3 < PATH_MAX_SDP) {
        char sdp[PATH_MAX_SDP];
        memcpy(sdp, data + 3, opened - 3);
        sdp[opened - 3] = 0;
        paths_take(link->paths, data[1], data[2] & SETTING_RELAY_ONLY, sdp);
    }
}

static void host_forwarded(void *context, uint32_t member, const uint8_t *message, size_t size)
{
    online_listener *listener = context;
    if (size < HEADER_SIZE) {
        return;
    }
    const uint8_t *session = message + 1;
    const uint8_t *body = message + HEADER_SIZE;
    size -= HEADER_SIZE;
    if (message[0] == MSG_HELLO) {
        host_hello(listener, member, session, body, size);
        return;
    }
    online_link *link = find_host_link(listener, session);
    if (!link) {
        return;
    }
    if (message[0] == MSG_CONFIRM_G) {
        host_confirm(link, member, body, size);
    } else if (message[0] == MSG_SEALED) {
        take_sealed(link, member, body, size);
    }
}

static void host_admitted(void *context, uint32_t member, const char *user, const char *password)
{
    for (online_link *link = links; link; link = link->next) {
        if (!link->is_guest && link->host == context && link->member == member && link->phase == PHASE_JOINED) {
            link->admitted = 1;
            snprintf(link->user, sizeof(link->user), "%s", user);
            snprintf(link->password, sizeof(link->password), "%s", password);
            use_server(link);
        }
    }
}

static void host_registered(void *context)
{
    online_listener *listener = context;
    int room = play_service_room(listener->service);
    if (room != listener->room) {
        listener->room = room;
        listener->ways_changed++;
    }
    listener->num_spent = 0; // a server that lost the room numbers its guests anew
    for (online_link *link = links; link; link = link->next) {
        if (!link->is_guest && link->host == listener) {
            link->admitted = 0;
        }
    }
}

// what the guest hears

static void guest_forwarded(void *context, uint32_t member, const uint8_t *message, size_t size)
{
    online_link *link = context;
    if (size < HEADER_SIZE || link->end != NET_END_NONE || memcmp(message + 1, link->session, SESSION_SIZE)) {
        return;
    }
    const uint8_t *body = message + HEADER_SIZE;
    size -= HEADER_SIZE;
    if (message[0] == MSG_SHARE && link->phase == PHASE_HELLO && size == PAKE_SHARE_SIZE) {
        pake_keys keys;
        if (!pake_finish(&link->exchange, body, &keys) || !pake_make_tag(&link->exchange, link->tag)) {
            end_link(link, NET_END_WRONG_CODE);
            return;
        }
        seal_init(&link->channel, &keys);
        memcpy(link->token, keys.rejoin, PAKE_REJOIN_SIZE);
        crypto_wipe(&keys, sizeof(keys));
        link->phase = PHASE_CONFIRM;
        link->next_send = now + RESEND_MILLIS;
        send_confirm(link);
    } else if (message[0] == MSG_CONFIRM_H && link->phase == PHASE_CONFIRM &&
        size == PAKE_TAG_SIZE + 1 + SEAL_OVERHEAD) {
        uint8_t settings;
        size_t opened = 0;
        if (!pake_check_tag(&link->exchange, body) ||
            !seal_open(&link->channel, &settings, body + PAKE_TAG_SIZE, size - PAKE_TAG_SIZE, &opened)) {
            end_link(link, NET_END_WRONG_CODE);
            return;
        }
        pake_clear(&link->exchange);
        join(link, settings);
    } else if (message[0] == MSG_SEALED) {
        take_sealed(link, member, body, size);
    } else if (message[0] == MSG_REJECT && size >= 1 && link->phase != PHASE_JOINED) {
        if (body[0] == REJECT_WRONG_CODE) {
            end_link(link, NET_END_WRONG_CODE);
        } else if (body[0] == REJECT_USED_UP) {
            end_link(link, NET_END_CODE_USED_UP);
        } else if (body[0] == REJECT_VERSION) {
            end_link(link, NET_END_VERSION);
        } // busy: keep asking
    }
}

static void guest_admitted(void *context, uint32_t member, const char *user, const char *password)
{
    online_link *link = context;
    link->admitted = 1;
    snprintf(link->user, sizeof(link->user), "%s", user);
    snprintf(link->password, sizeof(link->password), "%s", password);
    use_server(link);
}

static void guest_registered(void *context)
{
    online_link *link = context;
    link->admitted = 0;
    link->next_send = 0;
    if (link->phase == PHASE_SERVER) {
        link->phase = PHASE_HELLO;
    }
}

// time passing

static net_stage stage_of(const online_link *link)
{
    switch (link->phase) {
        case PHASE_SERVER:
            return play_service_stage(link->service);
        case PHASE_HELLO:
            return NET_STAGE_HOST;
        case PHASE_CONFIRM:
            return NET_STAGE_CODE;
        default:
            return link->opened ? NET_STAGE_DONE : NET_STAGE_PATH;
    }
}

static void send_bye(online_link *link)
{
    uint8_t bye = PAYLOAD_BYE;
    paths_send(link->paths, &bye, 1);
}

// A link the game has closed: delivers what it took, says goodbye and goes
static void drive_closing(online_link *link)
{
    if (link->end != NET_END_NONE) {
        link->dead = 1;
    } else if (now >= link->close_by || !ikcp_waitsnd(link->stream)) {
        if (now >= link->next_bye) {
            link->next_bye = now + BYE_MILLIS;
            send_bye(link);
            if (++link->byes == BYE_COUNT) {
                link->dead = 1;
            }
        }
    }
}

static void drive_joined(online_link *link, uint32_t passed)
{
    play_service *service = service_of(link);
    paths_poll(link->paths, now);
    if (link->end == NET_END_NONE) {
        ikcp_update(link->stream, (IUINT32) now);
    }
    int connected = paths_are_connected(link->paths);
    if (connected && !link->opened) {
        link->opened = 1;
        link->waited = 0;
    }
    if (link->opened) {
        uint64_t heard = paths_last_heard(link->paths);
        link->waited = heard != link->heard ? 0 : link->waited + passed;
        link->heard = heard;
    }
    int troubled = paths_are_troubled(link->paths, now);
    if (troubled && link->opened) {
        play_service_doubt(service);
    }
    if (play_service_is_registered(service)) {
        if (link->is_guest) {
            // lets the host know where to find us on the server, which then admits the two anew
            if ((troubled || !link->admitted) && now >= link->next_renew) {
                link->next_renew = now + RENEW_MILLIS;
                uint8_t renew = SEALED_RENEW;
                send_sealed(link, &renew, 1);
            }
        } else if (!link->admitted && now >= link->next_admit) {
            admit(link);
        }
    }
    if (link->closing) {
        drive_closing(link);
    } else if (!link->opened && link->waited > PATH_MILLIS) {
        end_link(link, NET_END_UNREACHABLE);
    } else if (link->opened && link->waited > SILENT_MILLIS) {
        end_link(link, NET_END_SILENT);
    }
}

static void drive(online_link *link)
{
    uint64_t gap = now - link->looked;
    uint32_t passed = gap < MAX_COUNTED_MILLIS ? (uint32_t) gap : MAX_COUNTED_MILLIS;
    link->looked = now;
    if (link->is_guest && link->end == NET_END_NONE) {
        play_service_poll(link->service, now);
        if (play_service_failure(link->service) != NET_END_NONE && link->phase != PHASE_JOINED) {
            end_link(link, play_service_failure(link->service));
        }
    }
    if (link->end != NET_END_NONE) {
        stop_paths(link);
        if (link->closing || (!link->is_guest && !link->handed)) {
            link->dead = 1;
        }
        return;
    }
    net_stage stage = link->phase == PHASE_REJECTED ? NET_STAGE_CODE : stage_of(link);
    if (stage != link->stage) {
        link->stage = stage;
        if (!link->opened) {
            link->waited = 0;
        }
    }
    if (!link->opened) {
        link->waited += passed;
    }
    if (link->phase == PHASE_JOINED) {
        drive_joined(link, passed);
    } else if (!link->is_guest) {
        if (link->waited > PENDING_MILLIS) {
            link->dead = 1;
        }
    } else if (link->phase != PHASE_SERVER) {
        if (link->waited > ANSWER_MILLIS) {
            end_link(link, NET_END_UNREACHABLE);
        } else if (now >= link->next_send && play_service_is_registered(link->service)) {
            link->next_send = now + RESEND_MILLIS;
            if (link->phase == PHASE_HELLO) {
                send_hello(link);
            } else {
                send_confirm(link);
            }
        }
    }
}

static void online_poll(void)
{
    now = clock_millis();
    for (online_listener *listener = listeners; listener; listener = listener->next) {
        play_service_poll(listener->service, now);
    }
    for (online_link *link = links; link; link = link->next) {
        if (!link->dead) {
            drive(link);
        }
    }
    for (online_link *link = links, *next; link; link = next) {
        next = link->next;
        if (link->dead) {
            free_link(link);
        }
    }
    for (online_listener *listener = listeners, *next; listener; listener = next) {
        next = listener->next;
        if (listener->closed && !listener->links) {
            free_listener(listener);
        }
    }
}

static void online_shutdown(void)
{
    // give links that are closing a moment to deliver
    for (uint64_t start = clock_millis(); clock_millis() - start < SHUTDOWN_MILLIS;) {
        online_poll();
        int closing = 0;
        for (online_link *link = links; link; link = link->next) {
            closing |= link->closing;
        }
        if (!closing) {
            break;
        }
        pause_millis(10);
    }
    while (links) {
        free_link(links);
    }
    while (listeners) {
        free_listener(listeners);
    }
}

// what the game calls

static const char *option(const net_options *options, const char *key)
{
    return options->get(options->context, key);
}

static net_listener *online_listen(const net_options *options, net_end *error)
{
    online_listener *listener = calloc(1, sizeof(online_listener));
    if (!listener || !code_new_secret(listener->secret)) {
        free(listener);
        *error = NET_END_LOCAL;
        return 0;
    }
    listener->listener.transport = &net_transport_online;
    listener->codes = 1;
    listener->room = -1;
    listener->relay_only = !strcmp(option(options, "relay"), "1");
    play_service_events events = { listener, host_forwarded, host_admitted, host_registered };
    listener->service = play_service_open(option(options, "server"), option(options, "password"), -1,
        &events, error);
    if (!listener->service) {
        crypto_wipe(listener, sizeof(*listener));
        free(listener);
        return 0;
    }
    listener->next = listeners;
    listeners = listener;
    return &listener->listener;
}

static void online_listener_status(net_listener *base, net_listener_status *status)
{
    online_listener *listener = (online_listener *) base;
    memset(status, 0, sizeof(*status));
    net_end failure = play_service_failure(listener->service);
    if (failure != NET_END_NONE) {
        status->state = NET_CLOSED;
        status->end = failure;
    } else if (listener->room < 0) {
        status->state = NET_CONNECTING;
    } else {
        status->state = NET_OPEN;
        status->end = is_used_up(listener) ? NET_END_CODE_USED_UP : NET_END_NONE;
        status->num_ways = is_used_up(listener) ? 0 : 1;
    }
    status->ways_changed = listener->ways_changed;
    snprintf(status->detail, sizeof(status->detail), "play server %s",
        play_service_is_registered(listener->service) ? "answering" : "not answering");
}

static int online_listener_way(net_listener *base, int index, net_way *way)
{
    online_listener *listener = (online_listener *) base;
    if (index != 0 || listener->room < 0 || is_used_up(listener)) {
        return 0;
    }
    way->kind = NET_WAY_CODE;
    char text[CODE_TEXT_SIZE];
    code_format(listener->room, listener->secret, text);
    snprintf(way->text, sizeof(way->text), "%s", text);
    return 1;
}

static net_link *online_accept(net_listener *base)
{
    for (online_link *link = links; link; link = link->next) {
        if (!link->is_guest && link->host == (online_listener *) base && !link->handed && !link->dead &&
            link->opened && link->end == NET_END_NONE) {
            link->handed = 1;
            return &link->link;
        }
    }
    return 0;
}

static void online_listener_close(net_listener *base)
{
    online_listener *listener = (online_listener *) base;
    listener->closed = 1;
    for (online_link *link = links, *next; link; link = next) {
        next = link->next;
        if (!link->is_guest && link->host == listener && !link->handed) {
            free_link(link);
        }
    }
    if (!listener->links) {
        free_listener(listener);
    }
}

// A guest's link into a room, with the secret the host knows
static net_link *start_guest(int room, const void *secret, size_t secret_size, int again,
    const net_options *options, net_end *error)
{
    now = clock_millis();
    online_link *link = new_link(1);
    if (!link) {
        *error = NET_END_LOCAL;
        return 0;
    }
    link->handed = 1;
    link->room = room;
    link->again = again;
    link->relay_only = !strcmp(option(options, "relay"), "1");
    link->secret_size = secret_size;
    memcpy(link->secret, secret, secret_size);
    play_service_events events = { link, guest_forwarded, guest_admitted, guest_registered };
    if (!net_random_bytes(link->session, SESSION_SIZE) || !pake_start(&link->exchange, PAKE_GUEST,
        link->secret, secret_size, link->session, VERSION, link->share)) {
        *error = NET_END_LOCAL;
        free_link(link);
        return 0;
    }
    link->service = play_service_open(option(options, "server"), 0, room, &events, error);
    if (!link->service) {
        free_link(link);
        return 0;
    }
    link->stage = NET_STAGE_SERVER;
    return &link->link;
}

static net_link *online_connect(const char *target, const net_options *options, net_end *error)
{
    int room;
    char secret[CODE_SECRET_SIZE];
    if (!code_parse(target, &room, secret)) {
        *error = NET_END_BAD_INPUT;
        return 0;
    }
    net_link *link = start_guest(room, secret, CODE_SECRET_SIZE - 1, 0, options, error);
    crypto_wipe(secret, sizeof(secret));
    return link;
}

static net_link *online_reconnect(net_link *lost, const net_options *options, net_end *error)
{
    online_link *link = (online_link *) lost;
    if (!link->is_guest || link->phase != PHASE_JOINED) {
        *error = NET_END_LOCAL;
        return 0;
    }
    return start_guest(link->room, link->token, PAKE_REJOIN_SIZE, 1, options, error);
}

static void online_status(net_link *base, net_link_status *status)
{
    online_link *link = (online_link *) base;
    memset(status, 0, sizeof(*status));
    status->state = link->end != NET_END_NONE ? NET_CLOSED : link->opened ? NET_OPEN : NET_CONNECTING;
    status->stage = link->stage;
    status->stage_millis = link->opened ? 0 : link->waited;
    status->route = link->paths ? paths_route(link->paths) : NET_ROUTE_UNKNOWN;
    status->end = link->end;
    status->round_trip_millis = link->paths ? paths_round_trip(link->paths) : -1;
    static const char *ROUTES[] = { "not connected", "local network", "direct", "relayed" };
    snprintf(status->detail, sizeof(status->detail), "online, %s", ROUTES[status->route]);
}

static int online_send(net_link *base, const void *data, size_t size)
{
    online_link *link = (online_link *) base;
    if (link->end != NET_END_NONE) {
        return -1;
    }
    if (!link->opened) {
        return 0;
    }
    int room = STREAM_MAX_WAITING - ikcp_waitsnd(link->stream);
    if (room <= 0 || !size) {
        return 0;
    }
    size_t most = (size_t) room * STREAM_SEGMENT;
    if (most > STREAM_MAX_SEND) {
        most = STREAM_MAX_SEND;
    }
    if (size > most) {
        size = most;
    }
    if (ikcp_send(link->stream, data, (int) size) < 0) {
        end_link(link, NET_END_LOCAL);
        return -1;
    }
    ikcp_flush(link->stream);
    return (int) size;
}

static int online_receive(net_link *base, void *data, size_t size)
{
    online_link *link = (online_link *) base;
    if (link->drained) {
        return -1;
    }
    size_t done = 0;
    uint8_t *out = data;
    while (done < size && link->stream) {
        if (!link->in_size) {
            int got = ikcp_recv(link->stream, (char *) link->in, sizeof(link->in));
            if (got <= 0) {
                break;
            }
            link->in_start = 0;
            link->in_size = got;
        }
        size_t count = size - done < link->in_size ? size - done : link->in_size;
        memcpy(out + done, link->in + link->in_start, count);
        link->in_start += count;
        link->in_size -= count;
        done += count;
    }
    if (!done && size && link->end != NET_END_NONE) {
        link->drained = 1;
        return -1;
    }
    return (int) done;
}

static void online_close(net_link *base)
{
    online_link *link = (online_link *) base;
    if (link->end == NET_END_NONE && link->opened) {
        link->closing = 1;
        link->close_by = clock_millis() + LINGER_MILLIS;
        ikcp_flush(link->stream);
    } else {
        free_link(link);
    }
}

#ifndef COOP_PLAY_SERVER
#define COOP_PLAY_SERVER ""
#endif

static const net_field FIELDS[] = {
    { "server", TR_COOP_FIELD_SERVER, 0, NET_FIELD_TEXT, COOP_PLAY_SERVER, 64, NET_FIELD_JOINING },
    { "password", TR_COOP_FIELD_PASSWORD, 0, NET_FIELD_SECRET, "", 64, NET_FIELD_HOSTING },
    { "relay", TR_COOP_FIELD_RELAY, 0, NET_FIELD_BOOL, "0", 1, NET_FIELD_ADVANCED },
};

const net_transport net_transport_online = {
    .api_version = NET_TRANSPORT_API,
    .id = "online",
    .name = TR_COOP_TRANSPORT_ONLINE,
    .capabilities = NET_CAP_CODE | NET_CAP_AUTHENTICATES,
    .fields = FIELDS,
    .num_fields = sizeof(FIELDS) / sizeof(FIELDS[0]),
    .listen = online_listen,
    .listener_status = online_listener_status,
    .listener_way = online_listener_way,
    .accept = online_accept,
    .listener_close = online_listener_close,
    .connect = online_connect,
    .reconnect = online_reconnect,
    .status = online_status,
    .send = online_send,
    .receive = online_receive,
    .close = online_close,
    .poll = online_poll,
    .shutdown = online_shutdown,
};
