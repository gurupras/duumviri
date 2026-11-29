#include "core/random.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define MAX_RANDOM 100

static struct {
    uint32_t iv1;
    uint32_t iv2;
    int8_t random1_7bit;
    int16_t random1_15bit;
    int8_t random2_7bit;
    int16_t random2_15bit;
    int pool_index;
    int32_t pool[MAX_RANDOM];
    time_t last_seed;
    struct {
        uint64_t state;
        uint64_t next_seed;
        int has_next_seed;
    } game;
} data;

void random_init(void)
{
    memset(&data, 0, sizeof(data));
    data.iv1 = 0x54657687;
    data.iv2 = 0x72641663;
}

static void update_current_values(void)
{
    data.random1_7bit = data.iv1 & 0x7f;
    data.random1_15bit = data.iv1 & 0x7fff;
    data.random2_7bit = data.iv2 & 0x7f;
    data.random2_15bit = data.iv2 & 0x7fff;
}

void random_generate_next(void)
{
    data.pool[data.pool_index++] = data.random1_7bit;
    if (data.pool_index >= MAX_RANDOM) {
        data.pool_index = 0;
    }
    for (int i = 0; i < 31; i++) {
        unsigned int r1 = (((data.iv1 & 0x10) >> 4) ^ data.iv1) & 1;
        unsigned int r2 = (((data.iv2 & 0x10) >> 4) ^ data.iv2) & 1;
        data.iv1 = data.iv1 >> 1;
        data.iv2 = data.iv2 >> 1;
        if (r1) {
            data.iv1 |= 0x40000000;
        }
        if (r2) {
            data.iv2 |= 0x40000000;
        }
    }
    update_current_values();
}

void random_generate_pool(void)
{
    data.pool_index = 0;
    for (int i = 0; i < MAX_RANDOM; i++) {
        random_generate_next();
    }
}

int8_t random_byte(void)
{
    return data.random1_7bit;
}

int8_t random_byte_alt(void)
{
    return data.random2_7bit;
}

int16_t random_short(void)
{
    return data.random1_15bit;
}

int16_t random_short_alt(void)
{
    return data.random2_15bit;
}


int32_t random_from_pool(int index)
{
    return data.pool[(data.pool_index + index) % MAX_RANDOM];
}

void random_load_state(buffer *buf)
{
    data.iv1 = buffer_read_u32(buf);
    data.iv2 = buffer_read_u32(buf);

    // Only the two seeds are saved. Derive everything else from them, so that a loaded game
    // does not depend on what ran before it.
    uint32_t iv1 = data.iv1;
    uint32_t iv2 = data.iv2;
    // the pool starts with the current values, which are still those of whatever ran before
    update_current_values();
    random_generate_pool();
    data.iv1 = iv1;
    data.iv2 = iv2;
    update_current_values();
}

void random_save_state(buffer *buf)
{
    buffer_write_u32(buf, data.iv1);
    buffer_write_u32(buf, data.iv2);
}

void random_set_next_game_seed(uint64_t seed)
{
    data.game.next_seed = seed;
    data.game.has_next_seed = 1;
}

void random_start_game_sequence(void)
{
    data.game.state = data.game.has_next_seed ?
        data.game.next_seed : (uint64_t) time(0) << 20 ^ (uint64_t) clock();
    data.game.has_next_seed = 0;
}

int random_for_game(void)
{
    // splitmix64
    uint64_t x = data.game.state += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return (int) (x & 0x7fffffff);
}

int random_between_for_game(int min, int max)
{
    int diff = max - min;
    return diff > 0 ? min + random_for_game() % diff : min;
}

int random_from_stdlib(void) {
    time_t t;
    t = time(&t);
    if (data.last_seed != t) {
        srand((unsigned int) t);
        data.last_seed = t;
    }
    return rand();
}

int random_between_from_stdlib(int min, int max)
{
    int diff = max - min;
    int rnd = 0;
    if (diff > 0) {
        rnd = random_from_stdlib() % diff;
    }
    return min + rnd;
}

double random_fractional_from_stdlib(void)
{
    return (double) random_from_stdlib() / (double) RAND_MAX;
}
