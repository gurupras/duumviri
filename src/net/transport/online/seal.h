#ifndef NET_ONLINE_SEAL_H
#define NET_ONLINE_SEAL_H

#include "net/transport/online/pake.h"

#include <stddef.h>
#include <stdint.h>

/**
 * @file
 * Sealing the datagrams between the two games: ChaCha20-Poly1305 with a key per direction.
 *
 * A sealed datagram is the data, encrypted, followed by an 8 byte counter and a 16 byte tag:
 * SEAL_OVERHEAD bytes more than the data. Each is accepted once. Lost and reordered ones are fine,
 * as long as one arrives no more than SEAL_WINDOW - 1 counters after the highest accepted.
 *
 * A message sent again must be sealed again: the same sealed bytes are refused the second time.
 *
 * One channel per set of keys: starting a second one from the same keys would use counters twice,
 * which gives the keys' protection away.
 */

#define SEAL_OVERHEAD 24
#define SEAL_WINDOW 1024
#define SEAL_MAX_DATA 65536

/**
 * Do not use the members
 */
typedef struct {
    uint8_t send_key[PAKE_KEY_SIZE];
    uint8_t receive_key[PAKE_KEY_SIZE];
    uint64_t next; // the counter of the next datagram sealed
    uint64_t highest; // one more than the highest counter accepted
    uint64_t seen[SEAL_WINDOW / 64];
} seal_channel;

void seal_init(seal_channel *channel, const pake_keys *keys);

/**
 * @param out Room for size + SEAL_OVERHEAD bytes; may be data itself
 * @return The size of the sealed datagram, or 0 if size is over SEAL_MAX_DATA
 */
size_t seal_datagram(seal_channel *channel, uint8_t *out, const uint8_t *data, size_t size);

/**
 * @param out Room for size - SEAL_OVERHEAD bytes; may be datagram itself
 * @param data_size Set to the size of the data
 * @return 1, or 0 for a datagram that is too short or too long, altered, not from the other side
 *         under these keys, already accepted, or too old. Nothing is written then
 */
int seal_open(seal_channel *channel, uint8_t *out, const uint8_t *datagram, size_t size,
    size_t *data_size);

/**
 * Wipes the channel
 */
void seal_clear(seal_channel *channel);

#endif // NET_ONLINE_SEAL_H
