// Tests of the cryptography of co-op over the internet, src/net/transport/online/: CPace against
// the vectors of draft-irtf-cfrg-cpace-21 (appendix B.1: X25519 with SHA-512), the exchange as a
// whole, and the sealing of datagrams. Exits with 0 if everything holds.

#include "net/transport/online/cpace.h"
#include "net/transport/online/pake.h"
#include "net/transport/online/random.h"
#include "net/transport/online/seal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int checks;

#define CHECK(condition) check((condition) != 0, #condition, __LINE__)

static void check(int holds, const char *what, int line)
{
    checks++;
    if (!holds) {
        failures++;
        printf("line %d: %s\n", line, what);
    }
}

static int from_hex(uint8_t *out, const char *hex)
{
    int count = 0;
    for (; hex[0] && hex[1]; hex += 2) {
        unsigned int byte;
        if (sscanf(hex, "%2x", &byte) != 1) {
            break;
        }
        out[count++] = (uint8_t) byte;
    }
    return count;
}

static int equals_hex(const uint8_t *value, const char *hex)
{
    uint8_t expected[256];
    int size = from_hex(expected, hex);
    return memcmp(value, expected, size) == 0;
}

static cpace_string string_of(const void *data, size_t size)
{
    cpace_string string = { data, size };
    return string;
}

// the draft's appendix B.1.1 to B.1.5
static void test_draft_vectors(void)
{
    static const char channel[] = "\x0b" "A_initiator" "\x0b" "B_responder";
    uint8_t sid[16], g[32], ya[32], yb[32], share_a[32], share_b[32], k[32], isk[64];
    from_hex(sid, "7e4b4791d6a8ef019b936c79fb7f2c57");

    cpace_generator(g, string_of("Password", 8), string_of(channel, sizeof(channel) - 1),
        string_of(sid, sizeof(sid)));
    CHECK(equals_hex(g, "d04bf6d41f6a289632a2e929fa29bebd51092512a7829fdde7d314b62f05a73f"));

    from_hex(ya, "21b4f4bd9e64ed355c3eb676a28ebedaf6d8f17bdc365995b319097153044080");
    from_hex(yb, "848b0779ff415f0af4ea14df9dd1d3c29ac41d836c7808896c4eba19c51ac40a");
    CHECK(cpace_scalar_mult(share_a, ya, g));
    CHECK(cpace_scalar_mult(share_b, yb, g));
    CHECK(equals_hex(share_a, "1d13c89278cdadd826f6d8d7f887701430f8380ddc17611cdd6dc989ce0c9f32"));
    CHECK(equals_hex(share_b, "248cccf6d5cdc3646f0ad593f9e6cef4e69d4945f8372e623512ecea32185623"));

    CHECK(cpace_scalar_mult(k, ya, share_b));
    CHECK(equals_hex(k, "5b067effbdc0b2a0e1d907b21ebb25cfedb96a852179a847c37e43ee71322c6b"));
    CHECK(cpace_scalar_mult(k, yb, share_a));
    CHECK(equals_hex(k, "5b067effbdc0b2a0e1d907b21ebb25cfedb96a852179a847c37e43ee71322c6b"));

    cpace_isk(isk, string_of(sid, sizeof(sid)), k, share_a, string_of("ADa", 3),
        share_b, string_of("ADb", 3));
    CHECK(equals_hex(isk, "6e19b875f7a561d6b3ca3dbb9ef42ac55de3e717881018204b8922b4d5e53bb2"
        "aa82c300bea7b65d2b671da71922ddf6472301b79bc270adfa8bf413285f2263"));
}

// appendix B.1.10: points of low order, some spelt with bit 255 set
static void test_low_order_points(void)
{
    static const struct {
        const char *u;
        const char *q;
        int aborts;
    } points[] = {
        { "0000000000000000000000000000000000000000000000000000000000000000", 0, 1 },
        { "0100000000000000000000000000000000000000000000000000000000000000", 0, 1 },
        { "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", 0, 1 },
        { "e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800", 0, 1 },
        { "5f9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f1157", 0, 1 },
        { "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", 0, 1 },
        { "daffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
          "d8e2c776bbacd510d09fd9278b7edcd25fc5ae9adfba3b6e040e8d3b71b21806", 0 },
        { "eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", 0, 1 },
        { "dbffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
          "c85c655ebe8be44ba9c0ffde69f2fe10194458d137f09bbff725ce58803cdb38", 0 },
        { "d9ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
          "db64dafa9b8fdd136914e61461935fe92aa372cb056314e1231bc4ec12417456", 0 },
        { "cdeb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b880",
          "e062dcd5376d58297be2618c7498f55baa07d7e03184e8aada20bca28888bf7a", 0 },
        { "4c9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f11d7",
          "993c6ad11c4c29da9a56f7691fd0ff8d732e49de6250b6c2e80003ff4629a175", 0 }
    };
    uint8_t scalar[32];
    from_hex(scalar, "af46e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449aff");
    for (size_t i = 0; i < sizeof(points) / sizeof(points[0]); i++) {
        uint8_t u[32], q[32], expected[32] = { 0 };
        from_hex(u, points[i].u);
        if (points[i].q) {
            from_hex(expected, points[i].q);
        }
        int usable = cpace_scalar_mult(q, scalar, u);
        CHECK(usable == !points[i].aborts);
        CHECK(!memcmp(q, expected, 32));

        // and the exchange refuses what must be refused
        pake_exchange exchange;
        pake_keys keys;
        uint8_t share[32], sid[16] = { 1 };
        CHECK(pake_start(&exchange, PAKE_HOST, "ABCD", 4, sid, 1, share));
        CHECK(pake_finish(&exchange, u, &keys) == !points[i].aborts);
        pake_clear(&exchange);
    }
}

// the map through Monocypher against an independent one in Python's integers (the reference in the
// draft's appendix A.5), with field elements on both sides of bit 254, of p and of bit 255
static void test_map(void)
{
    static const char *const elements[][2] = {
    { "0000000000000000000000000000000000000000000000000000000000000000",
      "0000000000000000000000000000000000000000000000000000000000000000" },
    { "0100000000000000000000000000000000000000000000000000000000000000",
      "9cdb525555555555555555555555555555555555555555555555555555555555" },
    { "0200000000000000000000000000000000000000000000000000000000000000",
      "b349328ee3388ee3388ee3388ee3388ee3388ee3388ee3388ee3388ee3388e63" },
    { "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff3f",
      "e439e39e77034e5b060f5236c6ebb840b0fdcb6da6a01e31d1622f2a35ac220c" },
    { "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff3f",
      "bcf24d5555555555555555555555555555555555555555555555555555555555" },
    { "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff3f",
      "80e5132b658f7f451b2b658f7f451b2b658f7f451b2b658f7f451b2b658f7f45" },
    { "0000000000000000000000000000000000000000000000000000000000000040",
      "bcf24d5555555555555555555555555555555555555555555555555555555555" },
    { "0100000000000000000000000000000000000000000000000000000000000040",
      "e439e39e77034e5b060f5236c6ebb840b0fdcb6da6a01e31d1622f2a35ac220c" },
    { "ebffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
      "b349328ee3388ee3388ee3388ee3388ee3388ee3388ee3388ee3388ee3388e63" },
    { "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
      "9cdb525555555555555555555555555555555555555555555555555555555555" },
    { "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
      "0000000000000000000000000000000000000000000000000000000000000000" },
    { "eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
      "9cdb525555555555555555555555555555555555555555555555555555555555" },
    { "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
      "1e5942dd97c756040d27755f1e5b11349cd47d796c45d07052f7e5b11541c349" },
    { "0500000000000000000000000000000000000000000000000000000000000080",
      "e967a8afafafafafafafafafafafafafafafafafafafafafafafafafafafaf2f" },
    { "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
      "1e5942dd97c756040d27755f1e5b11349cd47d796c45d07052f7e5b11541c349" },
    { "f5b165224a58b791df6af1d8303e61cdc4bb86c3d1c427103c344c41c4f5170f",
      "b30d4088610dfec2aab0b32d21084d32e4cbda04792c8dd5234b681cd0876841" },
    { "7bd5d47e446fcec2a3d811736110e5781bcccea696762e6116c6e9c996ccdf1a",
      "f0e96a92d3a99945b83aa18ab0b46c2085d0e31ec7f2322ca589700d75db0d79" },
    { "3129903ac1d45597a242fdf11f8f2b1a39f3c3e693114351dcbed4077173db02",
      "747dd91b85e9b4e28d2ba5122e68b2e7fe344f6d7bad50306007588bc163dc15" },
    { "b99e8306dda748a61e029a8a3f415b024a146cf0d98a98e1cf999661fe59ef6b",
      "3b8122cb80092a87d8673a4b6b822db75e17ba48d33762e621d4bcac07b8cb11" },
    { "df0e7337420c13f8f5d40f6ce079d1b987376f07bcb81287fdc8c038237ae070",
      "2d92c5202a02faafc4d6adc28336d4f86dd9ca7d65e1fe99cf93f28dc2c65908" },
    { "a0661970ef3f6df0148ded7e8a34888d396cab3b80d27f58df111a3b8f7c516b",
      "77a812a70efe8eb44ea1b6edba74978c38cc34441475b81901eec16a61a79141" },
    { "a90802389a78cdc29492a875f74ac6f3aa202f4ad9892fed75598005bac48aea",
      "b5c850b2f7784025c1cebdb42b30f15544021fc86f2b79d4629e77e8e09f7c06" },
    { "8f89ec5f79bd221616ca5f700608eca9153d28821562a11be30348c7a421e8a9",
      "fe2905b15a776b78a5136a93ab6529cbe7607297354e3373906a3a78d9228970" },
    };
    for (size_t i = 0; i < sizeof(elements) / sizeof(elements[0]); i++) {
        uint8_t element[32], u[32];
        from_hex(element, elements[i][0]);
        cpace_map(u, element);
        CHECK(equals_hex(u, elements[i][1]));
    }
}

typedef struct {
    pake_exchange guest;
    pake_exchange host;
    uint8_t guest_share[32];
    uint8_t host_share[32];
    pake_keys guest_keys;
    pake_keys host_keys;
} pair;

// up to both sides holding keys
static void exchange_shares(pair *p, const void *guest_secret, size_t guest_size, const void *host_secret,
    size_t host_size, int guest_version, int host_version, int same_session)
{
    uint8_t sid[16], other[16];
    CHECK(net_random_bytes(sid, sizeof(sid)));
    memcpy(other, sid, sizeof(sid));
    if (!same_session) {
        other[15] ^= 1;
    }
    CHECK(pake_start(&p->guest, PAKE_GUEST, guest_secret, guest_size, sid, (uint8_t) guest_version, p->guest_share));
    CHECK(pake_start(&p->host, PAKE_HOST, host_secret, host_size, other, (uint8_t) host_version, p->host_share));
    CHECK(pake_finish(&p->host, p->guest_share, &p->host_keys));
    CHECK(pake_finish(&p->guest, p->host_share, &p->guest_keys));
}

// 1 if both confirm, 0 if neither side takes the other's tag
static int confirm(pair *p)
{
    uint8_t guest_tag[32], host_tag[32];
    CHECK(!pake_make_tag(&p->host, host_tag)); // nothing from the host before the guest has proved itself
    CHECK(pake_make_tag(&p->guest, guest_tag));
    if (!pake_check_tag(&p->host, guest_tag)) {
        // that ended the host's exchange
        CHECK(!pake_check_tag(&p->host, guest_tag));
        CHECK(!pake_make_tag(&p->host, host_tag));
        CHECK(!pake_check_tag(&p->guest, host_tag));
        return 0;
    }
    CHECK(pake_make_tag(&p->host, host_tag));
    CHECK(memcmp(guest_tag, host_tag, 32));
    CHECK(pake_check_tag(&p->guest, host_tag));
    return 1;
}

static void test_exchange(void)
{
    pair p, q;
    exchange_shares(&p, "7QXM", 4, "7QXM", 4, 1, 1, 1);
    CHECK(!memcmp(p.guest_keys.send, p.host_keys.receive, 32));
    CHECK(!memcmp(p.guest_keys.receive, p.host_keys.send, 32));
    CHECK(memcmp(p.guest_keys.send, p.guest_keys.receive, 32));
    CHECK(!memcmp(p.guest_keys.rejoin, p.host_keys.rejoin, 32));
    CHECK(memcmp(p.guest_keys.rejoin, p.guest_keys.send, 32));
    CHECK(confirm(&p));
    // a tag sent again still passes; a forged one later does not undo what has passed
    uint8_t tag[32], forged[32] = { 0 };
    CHECK(pake_make_tag(&p.guest, tag));
    CHECK(pake_check_tag(&p.host, tag));
    CHECK(!pake_check_tag(&p.host, forged));
    CHECK(pake_make_tag(&p.host, tag));
    // a finished exchange takes no second share
    pake_keys keys;
    CHECK(!pake_finish(&p.guest, p.host_share, &keys));

    // the same secret gives other shares and keys each time
    exchange_shares(&q, "7QXM", 4, "7QXM", 4, 1, 1, 1);
    CHECK(memcmp(p.guest_share, q.guest_share, 32));
    CHECK(memcmp(p.guest_keys.send, q.guest_keys.send, 32));
    CHECK(memcmp(p.guest_keys.rejoin, q.guest_keys.rejoin, 32));

    // joining again with the token as the secret
    exchange_shares(&q, p.guest_keys.rejoin, 32, p.host_keys.rejoin, 32, 1, 1, 1);
    CHECK(confirm(&q));

    // whatever differs, nothing is confirmed
    exchange_shares(&q, "7QXM", 4, "7QXN", 4, 1, 1, 1);
    CHECK(memcmp(q.guest_keys.send, q.host_keys.receive, 32));
    CHECK(memcmp(q.guest_keys.rejoin, q.host_keys.rejoin, 32));
    CHECK(!confirm(&q));
    exchange_shares(&q, "7QXM", 4, "7QXM", 4, 1, 2, 1);
    CHECK(!confirm(&q));
    exchange_shares(&q, "7QXM", 4, "7QXM", 4, 1, 1, 0);
    CHECK(!confirm(&q));
    exchange_shares(&q, p.guest_keys.rejoin, 32, p.host_keys.rejoin, 31, 1, 1, 1);
    CHECK(!confirm(&q));

    // altered tags and shares, every bit of the tag
    for (int bit = 0; bit < 256; bit += 17) {
        exchange_shares(&q, "7QXM", 4, "7QXM", 4, 1, 1, 1);
        CHECK(pake_make_tag(&q.guest, tag));
        tag[bit / 8] ^= (uint8_t) (1 << (bit % 8));
        CHECK(!pake_check_tag(&q.host, tag));
    }
    uint8_t sid[16] = { 2 }, altered[32];
    CHECK(pake_start(&q.guest, PAKE_GUEST, "7QXM", 4, sid, 1, q.guest_share));
    CHECK(pake_start(&q.host, PAKE_HOST, "7QXM", 4, sid, 1, q.host_share));
    memcpy(altered, q.guest_share, 32);
    altered[3] ^= 4;
    CHECK(pake_finish(&q.host, altered, &q.host_keys));
    CHECK(pake_finish(&q.guest, q.host_share, &q.guest_keys));
    CHECK(!confirm(&q));

    // someone without the secret who sends the guest's own share and tag back
    CHECK(pake_start(&q.guest, PAKE_GUEST, "7QXM", 4, sid, 1, q.guest_share));
    CHECK(pake_finish(&q.guest, q.guest_share, &q.guest_keys));
    CHECK(pake_make_tag(&q.guest, tag));
    CHECK(!pake_check_tag(&q.guest, tag));

    // bad calls
    uint8_t long_secret[PAKE_SECRET_MAX + 1] = { 0 }, share[32], zero_share[32] = { 0 };
    CHECK(!pake_start(&q.guest, PAKE_GUEST, "7QXM", 0, sid, 1, share));
    CHECK(!pake_start(&q.guest, PAKE_GUEST, long_secret, sizeof(long_secret), sid, 1, share));
    CHECK(!pake_start(&q.guest, (pake_role) 2, "7QXM", 4, sid, 1, share));
    CHECK(!pake_finish(&q.guest, share, &keys));
    CHECK(!pake_make_tag(&q.guest, tag));
    CHECK(!pake_check_tag(&q.guest, tag));
    CHECK(pake_start(&q.guest, PAKE_GUEST, long_secret, PAKE_SECRET_MAX, sid, 1, share));
    CHECK(!pake_make_tag(&q.guest, tag)); // not before there are keys
    CHECK(!pake_finish(&q.guest, zero_share, &keys));
    CHECK(!pake_finish(&q.guest, share, &keys)); // that ended it
}

static void channels(seal_channel *guest, seal_channel *host)
{
    pair p;
    exchange_shares(&p, "7QXM", 4, "7QXM", 4, 1, 1, 1);
    seal_init(guest, &p.guest_keys);
    seal_init(host, &p.host_keys);
}

// opens into a buffer of its own and checks that a refusal writes nothing
static int opens(seal_channel *channel, const uint8_t *datagram, size_t size)
{
    static uint8_t out[SEAL_MAX_DATA + SEAL_OVERHEAD];
    static uint8_t untouched[SEAL_MAX_DATA + SEAL_OVERHEAD];
    memset(out, 0xa5, sizeof(out));
    memset(untouched, 0xa5, sizeof(untouched));
    size_t data_size = 12345;
    int result = seal_open(channel, out, datagram, size, &data_size);
    if (!result) {
        CHECK(data_size == 12345);
        CHECK(!memcmp(out, untouched, sizeof(out)));
    }
    return result;
}

static void test_sealing(void)
{
    seal_channel guest, host, other_guest, other_host;
    channels(&guest, &host);
    channels(&other_guest, &other_host);

    static uint8_t data[SEAL_MAX_DATA + 1], sealed[SEAL_MAX_DATA + SEAL_OVERHEAD + 1],
        out[SEAL_MAX_DATA + SEAL_OVERHEAD];
    for (size_t i = 0; i < sizeof(data); i++) {
        data[i] = (uint8_t) (i * 7 + 3);
    }
    static const size_t sizes[] = { 0, 1, 63, 64, 65, 1000, 1400, SEAL_MAX_DATA };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        size_t size = sizes[i], got = 0;
        CHECK(seal_datagram(&guest, sealed, data, size) == size + SEAL_OVERHEAD);
        if (size >= 16) {
            CHECK(memcmp(sealed, data, 16));
        }
        CHECK(seal_open(&host, out, sealed, size + SEAL_OVERHEAD, &got));
        CHECK(got == size && !memcmp(out, data, size));
        // the other way, in place both times
        memcpy(out, data, size);
        CHECK(seal_datagram(&host, out, out, size) == size + SEAL_OVERHEAD);
        CHECK(seal_open(&guest, out, out, size + SEAL_OVERHEAD, &got));
        CHECK(got == size && !memcmp(out, data, size));
    }
    CHECK(seal_datagram(&guest, sealed, data, SEAL_MAX_DATA + 1) == 0);
    CHECK(!opens(&host, sealed, SEAL_MAX_DATA + SEAL_OVERHEAD + 1));

    // replayed; a side's own datagram sent back; under other keys
    size_t size = seal_datagram(&guest, sealed, data, 100);
    CHECK(!opens(&guest, sealed, size));
    CHECK(!opens(&other_host, sealed, size));
    CHECK(opens(&host, sealed, size));
    CHECK(!opens(&host, sealed, size));

    // truncated to every length, lengthened, and altered in every bit: none accepted, and the
    // true one still is afterwards
    size = seal_datagram(&guest, sealed, data, 40);
    for (size_t length = 0; length < size; length++) {
        CHECK(!opens(&host, sealed, length));
    }
    sealed[size] = 0;
    CHECK(!opens(&host, sealed, size + 1));
    for (size_t bit = 0; bit < size * 8; bit++) {
        sealed[bit / 8] ^= (uint8_t) (1 << (bit % 8));
        CHECK(!opens(&host, sealed, size));
        sealed[bit / 8] ^= (uint8_t) (1 << (bit % 8));
    }
    CHECK(opens(&host, sealed, size));

    // reordered: within the window all are taken once; further back none
    channels(&guest, &host);
    enum { COUNT = SEAL_WINDOW + 10, SMALL = 4 + SEAL_OVERHEAD };
    static uint8_t many[COUNT][SMALL];
    for (int i = 0; i < COUNT; i++) {
        CHECK(seal_datagram(&guest, many[i], data, 4) == SMALL);
    }
    CHECK(opens(&host, many[COUNT - 1], SMALL));
    for (int i = 0; i < COUNT - SEAL_WINDOW; i++) {
        CHECK(!opens(&host, many[i], SMALL));
    }
    for (int i = COUNT - 2; i >= COUNT - SEAL_WINDOW; i--) {
        CHECK(opens(&host, many[i], SMALL));
    }
    for (int i = 0; i < COUNT; i++) {
        CHECK(!opens(&host, many[i], SMALL));
    }
}

// datagrams in a shuffled order, some twice, with jumps, against a plain record of what is due
static void test_window(void)
{
    enum { COUNT = 20000, SMALL = SEAL_OVERHEAD };
    static uint8_t sent[COUNT][SMALL];
    static uint8_t accepted[COUNT];
    seal_channel guest, host;
    channels(&guest, &host);
    for (int i = 0; i < COUNT; i++) {
        CHECK(seal_datagram(&guest, sent[i], 0, 0) == SMALL);
    }
    srand(1);
    int highest = -1, front = 0, wrong = 0;
    for (int step = 0; step < 200000; step++) {
        int pick;
        if (rand() % 500 == 0) {
            front += rand() % (3 * SEAL_WINDOW);
        } else if (rand() % 8 == 0) {
            front++;
        }
        pick = front - rand() % (SEAL_WINDOW + 40) + rand() % 4;
        if (pick < 0 || pick >= COUNT) {
            continue;
        }
        int due = !accepted[pick] && (highest < 0 || pick > highest - SEAL_WINDOW);
        size_t got;
        uint8_t out[1];
        if (seal_open(&host, out, sent[pick], SMALL, &got) != due) {
            wrong++;
        }
        if (due) {
            accepted[pick] = 1;
            if (pick > highest) {
                highest = pick;
            }
        }
    }
    CHECK(wrong == 0);
    CHECK(highest > COUNT / 2);
}

static void test_random(void)
{
    uint8_t a[1000] = { 0 }, b[1000] = { 0 };
    CHECK(net_random_bytes(a, sizeof(a)));
    CHECK(net_random_bytes(b, sizeof(b)));
    CHECK(memcmp(a, b, sizeof(a)));
    int zeros = 0;
    for (size_t i = 0; i < sizeof(a); i++) {
        zeros += !a[i];
    }
    CHECK(zeros < 40);
}

int main(void)
{
    test_draft_vectors();
    test_low_order_points();
    test_map();
    test_random();
    test_exchange();
    test_sealing();
    test_window();
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
