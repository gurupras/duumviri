#ifndef NET_ONLINE_RANDOM_H
#define NET_ONLINE_RANDOM_H

#include <stddef.h>

/**
 * @file
 * Random bytes for keys, codes and identifiers, from the operating system. Never the game's
 * generator, which both games must run alike.
 */

/**
 * @return 1, or 0 if the system gave none; the buffer must not be used then
 */
int net_random_bytes(void *buffer, size_t size);

#endif // NET_ONLINE_RANDOM_H
