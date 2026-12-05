#include "random.h"

#if defined(_WIN32)

#include <stdint.h>
#include <windows.h>
#include <bcrypt.h>

int net_random_bytes(void *buffer, size_t size)
{
    uint8_t *bytes = buffer;
    while (size) {
        ULONG part = size > 0x10000 ? 0x10000 : (ULONG) size;
        if (!BCRYPT_SUCCESS(BCryptGenRandom(NULL, bytes, part, BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
            return 0;
        }
        bytes += part;
        size -= part;
    }
    return 1;
}

#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)

#include <stdlib.h>

int net_random_bytes(void *buffer, size_t size)
{
    arc4random_buf(buffer, size);
    return 1;
}

#elif defined(__linux__)

#include <errno.h>
#include <stdint.h>
#include <sys/random.h>
#include <sys/types.h>

int net_random_bytes(void *buffer, size_t size)
{
    uint8_t *bytes = buffer;
    while (size) {
        ssize_t got = getrandom(bytes, size, 0);
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            return 0;
        }
        bytes += got;
        size -= (size_t) got;
    }
    return 1;
}

#else

// no known source: nothing that needs one starts
int net_random_bytes(void *buffer, size_t size)
{
    return 0;
}

#endif
