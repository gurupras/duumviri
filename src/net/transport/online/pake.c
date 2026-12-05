#include "pake.h"

#include "net/transport/online/cpace.h"
#include "net/transport/online/random.h"

#include "monocypher.h"
#include "monocypher-ed25519.h"

#include <string.h>

// what both sides must hold alike besides the secret: that this is co-op, and the version
#define CHANNEL "augustus-coop online"
// the two sides' associated data differ, so that a side's tag can never serve as the other's
#define GUEST_DATA "guest"
#define HOST_DATA "host"

#define GROUP_NAME "CPace255"
#define KEY_NAME "CPace255_ISK"
#define MAC_NAME "CPaceMac"
#define KEYS_INFO "augustus-coop online keys 1"

#define HASH_BLOCK 128

enum {
    STAGE_NONE,
    STAGE_STARTED,
    STAGE_FINISHED,
    STAGE_CONFIRMED // the other side's tag has passed
};

static const uint8_t zeros[HASH_BLOCK] = { 0 };

static cpace_string string_of(const void *data, size_t size)
{
    cpace_string string = { data, size };
    return string;
}

static cpace_string text(const char *value)
{
    return string_of(value, strlen(value));
}

// the length in LEB128, as the draft's prepend_len; returns how many bytes that took
static size_t encode_length(uint8_t out[10], size_t length)
{
    size_t count = 0;
    do {
        uint8_t byte = length & 0x7f;
        length >>= 7;
        out[count++] = length ? byte | 0x80 : byte;
    } while (length);
    return count;
}

static void hash_prefixed(crypto_sha512_ctx *hash, cpace_string string)
{
    uint8_t length[10];
    crypto_sha512_update(hash, length, encode_length(length, string.size));
    crypto_sha512_update(hash, string.data, string.size);
}

void cpace_fit_element(uint8_t element[CPACE_SIZE])
{
    // reduce: the value is p = 2^255 - 19 or more exactly when adding 19 reaches bit 255
    uint8_t reduced[CPACE_SIZE];
    unsigned int carry = 19;
    for (int i = 0; i < CPACE_SIZE; i++) {
        carry += element[i];
        reduced[i] = (uint8_t) carry;
        carry >>= 8;
    }
    uint8_t mask = (uint8_t) -(reduced[31] >> 7);
    reduced[31] &= 0x7f;
    for (int i = 0; i < CPACE_SIZE; i++) {
        element[i] = (uint8_t) ((element[i] & ~mask) | (reduced[i] & mask));
    }
    // if bit 254 is set, p - element has it clear and the same square
    uint8_t negated[CPACE_SIZE];
    unsigned int borrow = 0;
    for (int i = 0; i < CPACE_SIZE; i++) {
        unsigned int p = i == 0 ? 0xed : i == 31 ? 0x7f : 0xff;
        unsigned int difference = p - element[i] - borrow;
        negated[i] = (uint8_t) difference;
        borrow = (difference >> 8) & 1;
    }
    mask = (uint8_t) -((element[31] >> 6) & 1);
    for (int i = 0; i < CPACE_SIZE; i++) {
        element[i] = (uint8_t) ((element[i] & ~mask) | (negated[i] & mask));
    }
    crypto_wipe(reduced, sizeof(reduced));
    crypto_wipe(negated, sizeof(negated));
}

void cpace_map(uint8_t u[CPACE_SIZE], const uint8_t element[CPACE_SIZE])
{
    uint8_t fitted[CPACE_SIZE];
    memcpy(fitted, element, CPACE_SIZE);
    fitted[31] &= 0x7f;
    cpace_fit_element(fitted);
    // ignores bits 254 and 255, which are clear now
    crypto_elligator_map(u, fitted);
    crypto_wipe(fitted, sizeof(fitted));
}

void cpace_generator(uint8_t g[CPACE_SIZE], cpace_string secret, cpace_string channel,
    cpace_string session_id)
{
    // zeros after the secret fill the hash's first block, so that hashing takes as long for any
    uint8_t length[10];
    size_t used = 1 + sizeof(GROUP_NAME) - 1 + encode_length(length, secret.size) + secret.size;
    size_t padding = used < HASH_BLOCK - 1 ? HASH_BLOCK - 1 - used : 0;

    crypto_sha512_ctx hash;
    uint8_t digest[64];
    crypto_sha512_init(&hash);
    hash_prefixed(&hash, text(GROUP_NAME));
    hash_prefixed(&hash, secret);
    hash_prefixed(&hash, string_of(zeros, padding));
    hash_prefixed(&hash, channel);
    hash_prefixed(&hash, session_id);
    crypto_sha512_final(&hash, digest);
    cpace_map(g, digest);
    crypto_wipe(digest, sizeof(digest));
}

int cpace_scalar_mult(uint8_t result[CPACE_SIZE], const uint8_t scalar[CPACE_SIZE],
    const uint8_t point[CPACE_SIZE])
{
    crypto_x25519(result, scalar, point);
    return crypto_verify32(result, zeros) != 0;
}

void cpace_isk(uint8_t isk[CPACE_ISK_SIZE], cpace_string session_id,
    const uint8_t shared[CPACE_SIZE], const uint8_t share_a[CPACE_SIZE], cpace_string data_a,
    const uint8_t share_b[CPACE_SIZE], cpace_string data_b)
{
    crypto_sha512_ctx hash;
    crypto_sha512_init(&hash);
    hash_prefixed(&hash, text(KEY_NAME));
    hash_prefixed(&hash, session_id);
    hash_prefixed(&hash, string_of(shared, CPACE_SIZE));
    hash_prefixed(&hash, string_of(share_a, CPACE_SIZE));
    hash_prefixed(&hash, data_a);
    hash_prefixed(&hash, string_of(share_b, CPACE_SIZE));
    hash_prefixed(&hash, data_b);
    crypto_sha512_final(&hash, isk);
}

static const char *side_data(int role)
{
    return role == PAKE_GUEST ? GUEST_DATA : HOST_DATA;
}

int pake_start(pake_exchange *exchange, pake_role role, const void *secret, size_t secret_size,
    const uint8_t session_id[PAKE_SESSION_ID_SIZE], uint8_t version, uint8_t share[PAKE_SHARE_SIZE])
{
    pake_clear(exchange);
    if ((role != PAKE_GUEST && role != PAKE_HOST) || !secret || !secret_size || secret_size > PAKE_SECRET_MAX) {
        return 0;
    }
    if (!net_random_bytes(exchange->scalar, sizeof(exchange->scalar))) {
        pake_clear(exchange);
        return 0;
    }
    uint8_t channel[sizeof(CHANNEL)];
    memcpy(channel, CHANNEL, sizeof(CHANNEL) - 1);
    channel[sizeof(CHANNEL) - 1] = version;

    uint8_t g[CPACE_SIZE];
    cpace_generator(g, string_of(secret, secret_size), string_of(channel, sizeof(channel)),
        string_of(session_id, PAKE_SESSION_ID_SIZE));
    int usable = cpace_scalar_mult(exchange->own_share, exchange->scalar, g);
    crypto_wipe(g, sizeof(g));
    if (!usable) {
        pake_clear(exchange);
        return 0;
    }
    exchange->role = role;
    exchange->stage = STAGE_STARTED;
    memcpy(exchange->session_id, session_id, PAKE_SESSION_ID_SIZE);
    memcpy(share, exchange->own_share, PAKE_SHARE_SIZE);
    return 1;
}

int pake_finish(pake_exchange *exchange, const uint8_t peer_share[PAKE_SHARE_SIZE], pake_keys *keys)
{
    crypto_wipe(keys, sizeof(*keys));
    if (exchange->stage != STAGE_STARTED) {
        return 0;
    }
    uint8_t shared[CPACE_SIZE];
    if (!cpace_scalar_mult(shared, exchange->scalar, peer_share)) {
        pake_clear(exchange);
        return 0;
    }
    memcpy(exchange->peer_share, peer_share, PAKE_SHARE_SIZE);

    int guest = exchange->role == PAKE_GUEST;
    uint8_t isk[CPACE_ISK_SIZE];
    cpace_isk(isk, string_of(exchange->session_id, PAKE_SESSION_ID_SIZE), shared,
        guest ? exchange->own_share : exchange->peer_share, text(GUEST_DATA),
        guest ? exchange->peer_share : exchange->own_share, text(HOST_DATA));

    // the key of the confirmation tags, as the draft's section 10.4 suggests
    crypto_sha512_ctx hash;
    crypto_sha512_init(&hash);
    crypto_sha512_update(&hash, (const uint8_t *) MAC_NAME, sizeof(MAC_NAME) - 1);
    crypto_sha512_update(&hash, exchange->session_id, PAKE_SESSION_ID_SIZE);
    crypto_sha512_update(&hash, isk, sizeof(isk));
    crypto_sha512_final(&hash, exchange->mac_key);

    // everything else comes from the session key through HKDF
    uint8_t material[2 * PAKE_KEY_SIZE + PAKE_REJOIN_SIZE];
    crypto_sha512_hkdf(material, sizeof(material), isk, sizeof(isk),
        exchange->session_id, PAKE_SESSION_ID_SIZE, (const uint8_t *) KEYS_INFO, sizeof(KEYS_INFO) - 1);
    memcpy(keys->send, material + (guest ? 0 : PAKE_KEY_SIZE), PAKE_KEY_SIZE);
    memcpy(keys->receive, material + (guest ? PAKE_KEY_SIZE : 0), PAKE_KEY_SIZE);
    memcpy(keys->rejoin, material + 2 * PAKE_KEY_SIZE, PAKE_REJOIN_SIZE);

    crypto_wipe(material, sizeof(material));
    crypto_wipe(isk, sizeof(isk));
    crypto_wipe(shared, sizeof(shared));
    crypto_wipe(exchange->scalar, sizeof(exchange->scalar));
    exchange->stage = STAGE_FINISHED;
    return 1;
}

// the tag a side sends: over its own share and associated data
static void tag_of(const pake_exchange *exchange, int role, const uint8_t *share,
    uint8_t tag[PAKE_TAG_SIZE])
{
    uint8_t message[1 + PAKE_SHARE_SIZE + 1 + sizeof(GUEST_DATA)];
    const char *data = side_data(role);
    size_t data_size = strlen(data);
    size_t size = 0;
    message[size++] = PAKE_SHARE_SIZE;
    memcpy(message + size, share, PAKE_SHARE_SIZE);
    size += PAKE_SHARE_SIZE;
    message[size++] = (uint8_t) data_size;
    memcpy(message + size, data, data_size);
    size += data_size;

    uint8_t mac[64];
    crypto_sha512_hmac(mac, exchange->mac_key, sizeof(exchange->mac_key), message, size);
    memcpy(tag, mac, PAKE_TAG_SIZE);
    crypto_wipe(mac, sizeof(mac));
}

int pake_make_tag(const pake_exchange *exchange, uint8_t tag[PAKE_TAG_SIZE])
{
    int needed = exchange->role == PAKE_HOST ? STAGE_CONFIRMED : STAGE_FINISHED;
    if (exchange->stage < needed) {
        memset(tag, 0, PAKE_TAG_SIZE);
        return 0;
    }
    tag_of(exchange, exchange->role, exchange->own_share, tag);
    return 1;
}

int pake_check_tag(pake_exchange *exchange, const uint8_t tag[PAKE_TAG_SIZE])
{
    if (exchange->stage < STAGE_FINISHED) {
        return 0;
    }
    uint8_t expected[PAKE_TAG_SIZE];
    tag_of(exchange, exchange->role == PAKE_GUEST ? PAKE_HOST : PAKE_GUEST, exchange->peer_share, expected);
    int passes = crypto_verify32(expected, tag) == 0;
    crypto_wipe(expected, sizeof(expected));
    if (passes) {
        exchange->stage = STAGE_CONFIRMED;
    } else if (exchange->stage != STAGE_CONFIRMED) {
        pake_clear(exchange);
    }
    return passes;
}

void pake_clear(pake_exchange *exchange)
{
    crypto_wipe(exchange, sizeof(*exchange));
}
