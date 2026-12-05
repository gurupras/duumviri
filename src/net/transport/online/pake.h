#ifndef NET_ONLINE_PAKE_H
#define NET_ONLINE_PAKE_H

#include <stddef.h>
#include <stdint.h>

/**
 * @file
 * Turning the short secret of a play code into strong keys: CPace (draft-irtf-cfrg-cpace-21,
 * suite X25519 with SHA-512, initiator and responder), with key confirmation along its section
 * 10.4. Whoever takes part can try one secret per exchange; whoever only listens can try none.
 *
 * The guest starts. In order:
 *
 *  1. guest: pake_start, sends the version, the session id and its share
 *  2. host: pake_start with that version and session id, pake_finish with the guest's share,
 *     sends its own share
 *  3. guest: pake_finish with the host's share, pake_make_tag, sends the tag and what it seals
 *     (see seal.h)
 *  4. host: pake_check_tag. Only if that passes, pake_make_tag, sends the tag and what it seals
 *  5. guest: pake_check_tag
 *
 * A tag that does not pass means the other side has another secret (or someone altered a message):
 * that is what a host counts as a wrong try. Until a side has checked the other's tag, it does not
 * know who holds the keys.
 *
 * An exchange is used for one run: pake_start again for another. Nothing here logs anything, and
 * nothing an exchange or its keys hold may be logged.
 */

#define PAKE_SHARE_SIZE 32
#define PAKE_SESSION_ID_SIZE 16
#define PAKE_TAG_SIZE 32
#define PAKE_KEY_SIZE 32
#define PAKE_REJOIN_SIZE 32
#define PAKE_SECRET_MAX 64

typedef enum {
    PAKE_GUEST, // CPace's initiator
    PAKE_HOST
} pake_role;

typedef struct {
    uint8_t send[PAKE_KEY_SIZE]; // for seal_init, in this order
    uint8_t receive[PAKE_KEY_SIZE];
    // the same on both sides: the secret of a later exchange that joins again without typing
    uint8_t rejoin[PAKE_REJOIN_SIZE];
} pake_keys;

/**
 * Do not use the members; they are here so that an exchange needs no allocating
 */
typedef struct {
    int role;
    int stage;
    uint8_t scalar[32];
    uint8_t session_id[PAKE_SESSION_ID_SIZE];
    uint8_t own_share[PAKE_SHARE_SIZE];
    uint8_t peer_share[PAKE_SHARE_SIZE];
    uint8_t mac_key[64];
} pake_exchange;

/**
 * @param secret The code's secret part in its one canonical spelling (upper case, no look-alike
 *        letters left in), or a rejoin token. Both sides must pass the same bytes
 * @param secret_size From 1 to PAKE_SECRET_MAX
 * @param session_id Random, chosen by the guest for this run
 * @param version The version of the exchange's messages; sides that differ here do not agree
 * @param share Filled with what to send to the other side
 * @return 1, or 0 on bad arguments or when the system gives no random bytes
 */
int pake_start(pake_exchange *exchange, pake_role role, const void *secret, size_t secret_size,
    const uint8_t session_id[PAKE_SESSION_ID_SIZE], uint8_t version, uint8_t share[PAKE_SHARE_SIZE]);

/**
 * @return 1 and the keys, or 0 if the other side's share is not acceptable (a zero or low order
 *         point), which ends the exchange. A wrong secret is not noticed here but by the tags
 */
int pake_finish(pake_exchange *exchange, const uint8_t peer_share[PAKE_SHARE_SIZE], pake_keys *keys);

/**
 * This side's confirmation tag, after pake_finish. May be asked for again, to send again.
 *
 * @return 1, or 0 if it may not be given: a host gives none before the guest's tag has passed
 */
int pake_make_tag(const pake_exchange *exchange, uint8_t tag[PAKE_TAG_SIZE]);

/**
 * @return 1 if the other side's tag passes, which shows it has the same secret, and else 0. A tag
 *         that does not pass ends the exchange, unless one passed before: one exchange, one try
 */
int pake_check_tag(pake_exchange *exchange, const uint8_t tag[PAKE_TAG_SIZE]);

/**
 * Wipes the exchange
 */
void pake_clear(pake_exchange *exchange);

#endif // NET_ONLINE_PAKE_H
