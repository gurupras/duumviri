#ifndef NET_ONLINE_CPACE_H
#define NET_ONLINE_CPACE_H

#include <stddef.h>
#include <stdint.h>

/**
 * @file
 * The steps of CPace itself, as draft-irtf-cfrg-cpace-21 gives them for X25519 with SHA-512.
 * Only pake.c uses them, and the test, which puts the draft's vectors through them.
 */

#define CPACE_SIZE 32 // a point, a scalar, a field element
#define CPACE_ISK_SIZE 64

typedef struct {
    const void *data;
    size_t size;
} cpace_string;

/**
 * A field element of 255 bits to one of at most 254 bits that has the same square, which is all
 * the Elligator 2 map depends on. In place, in constant time
 */
void cpace_fit_element(uint8_t element[CPACE_SIZE]);

/**
 * map_to_curve_elligator2 of RFC 9380 for curve25519, the u coordinate only, of a field element
 * given as decodeUCoordinate leaves it: bit 255 ignored
 */
void cpace_map(uint8_t u[CPACE_SIZE], const uint8_t element[CPACE_SIZE]);

void cpace_generator(uint8_t g[CPACE_SIZE], cpace_string secret, cpace_string channel,
    cpace_string session_id);

/**
 * X25519
 *
 * @return 1, or 0 if the result is the neutral element, which must end the run
 */
int cpace_scalar_mult(uint8_t result[CPACE_SIZE], const uint8_t scalar[CPACE_SIZE],
    const uint8_t point[CPACE_SIZE]);

/**
 * The intermediate session key, initiator and responder: a is the initiator
 */
void cpace_isk(uint8_t isk[CPACE_ISK_SIZE], cpace_string session_id,
    const uint8_t shared[CPACE_SIZE], const uint8_t share_a[CPACE_SIZE], cpace_string data_a,
    const uint8_t share_b[CPACE_SIZE], cpace_string data_b);

#endif // NET_ONLINE_CPACE_H
