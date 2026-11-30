#ifndef NET_RECORDING_FILE_H
#define NET_RECORDING_FILE_H

#include <stddef.h>
#include <stdint.h>

/**
 * @file
 * The file a recorded game is kept in.
 *
 * A header says what made it, followed by entries, each with its size, its type and the time
 * since the recording began. All numbers are little endian. The file is written as the game is
 * played, so one from a game that crashed is whole up to its last few entries.
 */

#define RECORDING_EXTENSION "augrec"
#define RECORDING_BUILD_ID_LENGTH 64
// the most a file may grow to, which is many hours of play
#define RECORDING_MAX_BYTES (512 * 1024 * 1024)

typedef enum {
    RECORDING_CITY = 1, // a city to start from, as the co-op host sends it
    RECORDING_STEP, // one step on it, as the co-op host sends it
    RECORDING_CHECK, // step, hash of the city after it, and now and then a hash of each of its parts
    RECORDING_VIEW, // step, and what the player was looking at from then on
    RECORDING_END // the recording was ended; a file without this was cut short
} recording_entry_type;

typedef struct {
    uint32_t protocol; // the co-op protocol, which says how cities and steps are laid out
    char build_id[RECORDING_BUILD_ID_LENGTH];
    uint64_t assets; // fingerprint of the picture numbering
} recording_origin;

typedef struct {
    recording_entry_type type;
    uint32_t millis;
    const uint8_t *payload; // valid until the next read or close
    size_t size;
} recording_entry;

/**
 * Starts a new file
 * @return 1 on success
 */
int recording_file_create(const char *path, const recording_origin *origin);

/**
 * @return 0 on success, or why the entry could not be added
 */
const char *recording_file_write(recording_entry_type type, const void *payload, size_t size);

/**
 * Hands what was written to the operating system, so that a crash of the game cannot lose it
 * @return 0 on success, or why not
 */
const char *recording_file_flush(void);

/**
 * Marks the end and closes the file being written, if any
 * @return 1 on success
 */
int recording_file_finish(void);

/**
 * Opens a file for reading
 * @return 1 on success, 0 if it cannot be opened or is not a recording this program can read
 */
int recording_file_open(const char *path, recording_origin *origin);

/**
 * @return 1 with the next entry, 0 at the end of the file or where it was cut short,
 *         -1 if what follows makes no sense
 */
int recording_file_read(recording_entry *entry);

void recording_file_close(void);

#endif // NET_RECORDING_FILE_H
