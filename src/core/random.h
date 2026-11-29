#ifndef CORE_RANDOM_H
#define CORE_RANDOM_H

#include <stdint.h>

#include "core/buffer.h"

/**
 * @file
 * Random number generation.
 */

/**
 * Initializes the pseudo-random number generator
 */
void random_init(void);

/**
 * Generates the next pseudo-random random_byte
 */
void random_generate_next(void);

/**
 * Generates the pool of random bytes
 */
void random_generate_pool(void);

/**
 * Gets the current random 7-bit byte
 * @return Random 7-bit byte
 */
int8_t random_byte(void);

/**
 * Gets the current alternative random 7-bit byte
 * @return Alternative random 7-bits byte
 */
int8_t random_byte_alt(void);

/**
 * Gets the current random 15-bit short
 * @return Random 15-bits short
 */
int16_t random_short(void);

/**
 * Gets the current alternative random 15-bit short
 * @return Alternative Random 15-bits short
 */
int16_t random_short_alt(void);

/**
 * Gets a random integer from the pool at the specified index
 * @param index Index to use
 * @return Random integer from the pool
 */
int32_t random_from_pool(int index);

/**
 * Save data to buffer
 * @param buf Buffer to save to
 */
void random_save_state(buffer *buf);

/**
 * Load data from buffer
 * @param buf Buffer to read from
 */
void random_load_state(buffer *buf);

/**
 * Sets the seed of the next sequence started by random_start_game_sequence, so that
 * several players can use the same one
 * @param seed Seed
 */
void random_set_next_game_seed(uint64_t seed);

/**
 * Starts a new sequence for random_for_game, called whenever a game or scenario is loaded.
 * Seeded by the clock unless a seed was set.
 */
void random_start_game_sequence(void);

/**
 * Random number for anything that changes the state of the game. The same seed and the same
 * calls give the same numbers. Do not call it from drawing or other interface code.
 * @return Random non-negative integer
 */
int random_for_game(void);

/**
 * Like random_for_game, in the range [min, max)
 */
int random_between_for_game(int min, int max);

/**
 * Random number from the C library, seeded by the clock. Only for sound, graphics and
 * other things that do not change the state of the game.
 */
int random_from_stdlib(void);

int random_between_from_stdlib(int min, int max);

double random_fractional_from_stdlib(void);

#endif // CORE_RANDOM_H
