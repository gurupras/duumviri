#include "seal.h"

#include "monocypher.h"

#include <string.h>

#define COUNTER_SIZE 8
#define MAC_SIZE 16
#define NONCE_SIZE 12

#if SEAL_OVERHEAD != COUNTER_SIZE + MAC_SIZE
#error the overhead is the counter and the tag
#endif

static void make_nonce(uint8_t nonce[NONCE_SIZE], uint64_t counter)
{
    memset(nonce, 0, NONCE_SIZE);
    for (int i = 0; i < COUNTER_SIZE; i++) {
        nonce[NONCE_SIZE - 1 - i] = (uint8_t) (counter >> (8 * i));
    }
}

void seal_init(seal_channel *channel, const pake_keys *keys)
{
    memset(channel, 0, sizeof(*channel));
    memcpy(channel->send_key, keys->send, PAKE_KEY_SIZE);
    memcpy(channel->receive_key, keys->receive, PAKE_KEY_SIZE);
}

size_t seal_datagram(seal_channel *channel, uint8_t *out, const uint8_t *data, size_t size)
{
    // the last counter is never used: highest, one more than a counter, must hold it
    if (size > SEAL_MAX_DATA || channel->next == UINT64_MAX) {
        return 0;
    }
    uint64_t counter = channel->next++;
    uint8_t nonce[NONCE_SIZE];
    make_nonce(nonce, counter);

    uint8_t *trailer = out + size;
    uint8_t mac[MAC_SIZE];
    crypto_aead_ctx aead;
    crypto_aead_init_ietf(&aead, channel->send_key, nonce);
    crypto_aead_write(&aead, out, mac, 0, 0, data, size);
    crypto_wipe(&aead, sizeof(aead));
    memcpy(trailer, nonce + NONCE_SIZE - COUNTER_SIZE, COUNTER_SIZE);
    memcpy(trailer + COUNTER_SIZE, mac, MAC_SIZE);
    return size + SEAL_OVERHEAD;
}

static int was_seen(const seal_channel *channel, uint64_t counter)
{
    return (channel->seen[counter % SEAL_WINDOW / 64] >> (counter % 64)) & 1;
}

static void mark_seen(seal_channel *channel, uint64_t counter, int seen)
{
    uint64_t bit = (uint64_t) 1 << (counter % 64);
    if (seen) {
        channel->seen[counter % SEAL_WINDOW / 64] |= bit;
    } else {
        channel->seen[counter % SEAL_WINDOW / 64] &= ~bit;
    }
}

int seal_open(seal_channel *channel, uint8_t *out, const uint8_t *datagram, size_t size,
    size_t *data_size)
{
    if (size < SEAL_OVERHEAD || size > SEAL_MAX_DATA + SEAL_OVERHEAD) {
        return 0;
    }
    size_t length = size - SEAL_OVERHEAD;
    const uint8_t *trailer = datagram + length;
    uint64_t counter = 0;
    for (int i = 0; i < COUNTER_SIZE; i++) {
        counter = counter << 8 | trailer[i];
    }
    if (counter == UINT64_MAX) {
        return 0;
    }
    if (counter < channel->highest &&
        (channel->highest - counter > SEAL_WINDOW || was_seen(channel, counter))) {
        return 0;
    }
    uint8_t nonce[NONCE_SIZE];
    make_nonce(nonce, counter);
    crypto_aead_ctx aead;
    crypto_aead_init_ietf(&aead, channel->receive_key, nonce);
    int bad = crypto_aead_read(&aead, out, trailer + COUNTER_SIZE, 0, 0, datagram, length);
    crypto_wipe(&aead, sizeof(aead));
    if (bad) {
        return 0;
    }
    // only what has proved genuine moves the window
    if (counter >= channel->highest) {
        if (counter - channel->highest >= SEAL_WINDOW) {
            memset(channel->seen, 0, sizeof(channel->seen));
        } else {
            for (uint64_t c = channel->highest; c < counter; c++) {
                mark_seen(channel, c, 0);
            }
        }
        channel->highest = counter + 1;
    }
    mark_seen(channel, counter, 1);
    *data_size = length;
    return 1;
}

void seal_clear(seal_channel *channel)
{
    crypto_wipe(channel, sizeof(*channel));
}
