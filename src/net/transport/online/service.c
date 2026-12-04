#include "service.h"

#include "net/transport/online/bytes.h"
#include "net/transport/online/random.h"
#include "platform/net.h"

#include "monocypher.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC 0xc5
#define VERSION 2
#define HEADER_SIZE 4
#define NO_ROOM 0xffff

#define RESEND_MILLIS 500
#define NO_HOST_RETRY_MILLIS 2000
#define NO_HOST_TRIES 3
#define TOO_MANY_TRIES 5 // a guest told to wait, before giving up: longer than the server makes one
#define GIVE_UP_MILLIS 10000 // for the first time into a room
#define REGISTER_TRIES 6 // then the cookie may be stale: start again
#define KEEP_MILLIS 10000
#define DOUBT_MILLIS 1000
#define KEEPS_UNANSWERED 3
#define MAX_PACKETS_PER_POLL 4000

enum {
    MSG_HELLO = 1, MSG_COOKIE, MSG_HOST, MSG_ROOM, MSG_JOIN, MSG_JOINED, MSG_NO_HOST, MSG_FORWARD,
    MSG_ADMIT, MSG_ADMITTED, MSG_KEEP, MSG_KEPT, MSG_LEAVE, MSG_ERROR
};

enum { ERROR_PASSWORD = 1, ERROR_FULL, ERROR_TOO_MANY, ERROR_VERSION, ERROR_BLOCKED };

typedef enum { SAYING_HELLO, REGISTERING, REGISTERED } service_state;

struct play_service {
    play_service_events events;
    platform_net_socket socket;
    platform_net_address server;
    char ip[PLATFORM_NET_ADDRESS_SIZE];
    int is_host;
    uint8_t password_key[32];
    int room; // wanted, then had; NO_ROOM if any will do
    service_state state;
    int was_registered;
    net_end failure;
    uint8_t nonce[8];
    uint8_t cookie[16];
    uint8_t identity[16];
    uint8_t token[8];
    uint32_t member; // a guest's own number
    uint64_t admit_count;
    int answered; // the server has answered at all
    int register_tries;
    int no_host_replies;
    int told_to_wait;
    uint64_t started; // 0 until the first poll
    uint64_t next_send;
    uint64_t last_keep;
    int unanswered_keeps;
    int doubted;
};

static void send_message(play_service *s, int type, const uint8_t *body, size_t size)
{
    uint8_t packet[HEADER_SIZE + 12 + SERVICE_MAX_FORWARD];
    packet[0] = MAGIC;
    packet[1] = VERSION;
    packet[2] = (uint8_t) type;
    packet[3] = 0;
    memcpy(packet + HEADER_SIZE, body, size);
    platform_net_udp_send(s->socket, &s->server, packet, HEADER_SIZE + size);
}

static void send_hello(play_service *s)
{
    uint8_t body[60] = { 0 };
    memcpy(body, s->nonce, 8);
    send_message(s, MSG_HELLO, body, sizeof(body));
}

// A host proves that it has the password by a keyed hash over the type and what it sends
static void sign(const play_service *s, int type, uint8_t *body, size_t size)
{
    uint8_t signed_data[64];
    signed_data[0] = (uint8_t) type;
    memcpy(signed_data + 1, body, size);
    crypto_blake2b_keyed(body + size, 16, s->password_key, sizeof(s->password_key), signed_data, size + 1);
}

static void send_register(play_service *s)
{
    uint8_t body[54] = { 0 };
    memcpy(body, s->cookie, 16);
    put16(body + 16, (uint16_t) s->room);
    memcpy(body + 18, s->identity, 16);
    if (s->is_host) {
        memcpy(body + 34, &s->server.ip, 4);
        sign(s, MSG_HOST, body, 38);
        send_message(s, MSG_HOST, body, 54);
    } else {
        send_message(s, MSG_JOIN, body, 50);
    }
}

static void send_keep(play_service *s)
{
    uint8_t body[32] = { 0 };
    memcpy(body, s->token, 8);
    send_message(s, MSG_KEEP, body, sizeof(body));
}

void play_service_forward(play_service *s, uint32_t member, const uint8_t *data, size_t size)
{
    if (s->state != REGISTERED || size > SERVICE_MAX_FORWARD) {
        return;
    }
    uint8_t body[12 + SERVICE_MAX_FORWARD];
    memcpy(body, s->token, 8);
    put32(body + 8, member);
    memcpy(body + 12, data, size);
    send_message(s, MSG_FORWARD, body, 12 + size);
}

void play_service_admit(play_service *s, uint32_t member)
{
    if (s->state != REGISTERED || !s->is_host) {
        return;
    }
    uint8_t body[128] = { 0 };
    memcpy(body, s->token, 8);
    put32(body + 8, member);
    put64(body + 12, ++s->admit_count);
    sign(s, MSG_ADMIT, body, 20);
    send_message(s, MSG_ADMIT, body, sizeof(body));
}

// Splits "name" or "name:port"
static int parse_server(const char *server, char *host, size_t host_size, uint16_t *port)
{
    const char *colon = strrchr(server, ':');
    size_t length = colon ? (size_t) (colon - server) : strlen(server);
    if (!length || length >= host_size) {
        return 0;
    }
    memcpy(host, server, length);
    host[length] = 0;
    *port = SERVICE_DEFAULT_PORT;
    if (colon) {
        const char *digits = colon + 1;
        size_t count = strlen(digits);
        if (!count || count > 5 || strspn(digits, "0123456789") != count || atoi(digits) < 1 || atoi(digits) > 65535) {
            return 0;
        }
        *port = (uint16_t) atoi(digits);
    }
    return 1;
}

static int start_again(play_service *s)
{
    s->state = SAYING_HELLO;
    s->next_send = 0;
    s->register_tries = 0;
    return net_random_bytes(s->nonce, sizeof(s->nonce));
}

play_service *play_service_open(const char *server, const char *password, int room,
    const play_service_events *events, net_end *error)
{
    char host[256];
    uint16_t port;
    if (!server || !*server) {
        *error = NET_END_SERVER_UNSET;
        return 0;
    }
    if (!parse_server(server, host, sizeof(host), &port)) {
        *error = NET_END_BAD_INPUT;
        return 0;
    }
    play_service *s = calloc(1, sizeof(play_service));
    if (!s) {
        *error = NET_END_LOCAL;
        return 0;
    }
    s->events = *events;
    s->socket = PLATFORM_NET_INVALID;
    s->is_host = password != 0;
    s->room = room < 0 ? NO_ROOM : room;
    if (password) {
        crypto_blake2b(s->password_key, sizeof(s->password_key), (const uint8_t *) password, strlen(password));
    }
    if (!platform_net_udp_resolve(host, port, &s->server)) {
        *error = NET_END_NOT_FOUND;
        play_service_close(s);
        return 0;
    }
    const uint8_t *ip = (const uint8_t *) &s->server.ip;
    snprintf(s->ip, sizeof(s->ip), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    s->socket = platform_net_udp_open();
    if (s->socket == PLATFORM_NET_INVALID || !net_random_bytes(s->identity, sizeof(s->identity)) ||
        !start_again(s)) {
        *error = NET_END_LOCAL;
        play_service_close(s);
        return 0;
    }
    *error = NET_END_NONE;
    return s;
}

void play_service_close(play_service *s)
{
    if (!s) {
        return;
    }
    if (s->socket != PLATFORM_NET_INVALID) {
        if (s->state == REGISTERED) {
            send_message(s, MSG_LEAVE, s->token, sizeof(s->token));
        }
        platform_net_close(s->socket);
    }
    crypto_wipe(s, sizeof(*s));
    free(s);
}

static void registered(play_service *s, uint64_t now)
{
    s->state = REGISTERED;
    s->was_registered = 1;
    s->last_keep = now;
    s->unanswered_keeps = 0;
    s->doubted = 0;
    s->events.registered(s->events.context);
}

static void refused(play_service *s, int code, uint64_t now)
{
    if (code == ERROR_TOO_MANY && !s->is_host && s->state == REGISTERING && ++s->told_to_wait < TOO_MANY_TRIES) {
        s->next_send = now + NO_HOST_RETRY_MILLIS;
        return;
    }
    if (!s->was_registered) {
        s->failure = code == ERROR_VERSION ? NET_END_VERSION :
            code == ERROR_BLOCKED ? NET_END_BLOCKED : NET_END_SERVER_REFUSED;
    }
}

static void handle(play_service *s, const uint8_t *packet, size_t size, uint64_t now)
{
    if (size < HEADER_SIZE || packet[0] != MAGIC) {
        return;
    }
    int type = packet[2];
    const uint8_t *body = packet + HEADER_SIZE;
    size -= HEADER_SIZE;
    if (type == MSG_ERROR) {
        if (size >= 1) {
            refused(s, body[0], now);
        }
        return;
    }
    s->answered = 1;
    s->unanswered_keeps = 0;
    s->doubted = 0;
    if (type == MSG_COOKIE) {
        if (s->state == SAYING_HELLO && size >= 24 && !memcmp(body, s->nonce, 8)) {
            memcpy(s->cookie, body + 8, 16);
            s->state = REGISTERING;
            s->next_send = 0;
        }
    } else if (type == MSG_ROOM) {
        if (s->is_host && s->state == REGISTERING && size >= 16) {
            s->room = get16(body);
            memcpy(s->token, body + 2, 8);
            registered(s, now);
        }
    } else if (type == MSG_JOINED) {
        if (!s->is_host && s->state == REGISTERING && size >= 20) {
            memcpy(s->token, body + 2, 8);
            s->member = get32(body + 10);
            s->no_host_replies = 0;
            s->told_to_wait = 0;
            registered(s, now);
        }
    } else if (type == MSG_NO_HOST) {
        if (!s->is_host && s->state == REGISTERING) {
            // a host that lost the server may be a moment behind
            if (++s->no_host_replies >= NO_HOST_TRIES && !s->was_registered) {
                s->failure = NET_END_NO_HOST;
            }
            s->next_send = now + NO_HOST_RETRY_MILLIS;
        }
    } else if (type == MSG_FORWARD) {
        if (s->state == REGISTERED && size >= 4) {
            s->events.forwarded(s->events.context, get32(body), body + 4, size - 4);
        }
    } else if (type == MSG_ADMITTED) {
        if (s->state == REGISTERED && size >= 52) {
            uint32_t member = get32(body);
            if (s->is_host || member == s->member) {
                char user[SERVICE_USER_SIZE] = { 0 };
                char password[SERVICE_PASSWORD_SIZE] = { 0 };
                memcpy(user, body + 4, SERVICE_USER_SIZE - 1);
                memcpy(password, body + 20, SERVICE_PASSWORD_SIZE - 1);
                s->events.admitted(s->events.context, member, user, password);
            }
        }
    }
}

static void timers(play_service *s, uint64_t now)
{
    if (s->state == REGISTERED) {
        uint64_t interval = s->doubted || s->unanswered_keeps ? DOUBT_MILLIS : KEEP_MILLIS;
        if (now - s->last_keep < interval) {
            return;
        }
        if (s->unanswered_keeps >= KEEPS_UNANSWERED) {
            // the server stopped answering, perhaps restarted: register again, in the same room
            start_again(s);
        } else {
            s->last_keep = now;
            s->unanswered_keeps++;
            send_keep(s);
        }
        return;
    }
    if (!s->was_registered && now - s->started > GIVE_UP_MILLIS) {
        s->failure = !s->answered ? NET_END_SERVER_SILENT : s->no_host_replies ? NET_END_NO_HOST :
            NET_END_SERVER_SILENT;
        return;
    }
    if (now < s->next_send) {
        return;
    }
    s->next_send = now + RESEND_MILLIS;
    if (s->state == REGISTERING && ++s->register_tries > REGISTER_TRIES) {
        start_again(s);
        s->next_send = now + RESEND_MILLIS;
    }
    if (s->state == SAYING_HELLO) {
        send_hello(s);
    } else {
        send_register(s);
    }
}

void play_service_poll(play_service *s, uint64_t now)
{
    if (s->failure != NET_END_NONE) {
        return;
    }
    if (!s->started) {
        s->started = now;
    }
    // receive before the timers, so that a game that stalled does not look like a silent server
    uint8_t packet[2048];
    for (int i = 0; i < MAX_PACKETS_PER_POLL; i++) {
        platform_net_address from;
        int size = platform_net_udp_receive(s->socket, &from, packet, sizeof(packet));
        if (size <= 0) {
            break;
        }
        if (from.ip == s->server.ip && from.port == s->server.port) {
            handle(s, packet, size, now);
        }
    }
    if (s->failure == NET_END_NONE) {
        timers(s, now);
    }
}

net_end play_service_failure(const play_service *s)
{
    return s->failure;
}

int play_service_is_registered(const play_service *s)
{
    return s->state == REGISTERED;
}

int play_service_room(const play_service *s)
{
    return s->room;
}

net_stage play_service_stage(const play_service *s)
{
    return s->answered ? NET_STAGE_HOST : NET_STAGE_SERVER;
}

const char *play_service_ip(const play_service *s)
{
    return s->ip;
}

uint16_t play_service_port(const play_service *s)
{
    return s->server.port;
}

void play_service_doubt(play_service *s)
{
    s->doubted = 1;
}
