#ifndef NET_COOP_FILES_H
#define NET_COOP_FILES_H

#include "core/buffer.h"

#include <stddef.h>
#include <stdint.h>

/**
 * @file
 * The files a co-op guest may need to show a city the way the host does: the city's custom
 * campaign, and the pictures, sounds and videos it uses from the community folder.
 *
 * The host lists them, the guest says which it lacks and, if its player allows it, the host
 * sends those. A guest takes nothing from the host on trust: it receives only files it asked
 * for, only into the campaigns and community folders, only of kinds the game reads as data,
 * and never over a file it already has.
 */

#define COOP_FILES_MAX_COUNT 4096
#define COOP_FILES_MAX_TOTAL_SIZE (UINT32_C(1) << 30)
#define COOP_FILES_MAX_PATH 200 // in bytes of UTF-8, with the terminator
#define COOP_FILES_CHUNK_SIZE (32 * 1024)

typedef struct {
    char path[COOP_FILES_MAX_PATH]; // from the user folder, such as "community/audio/a.mp3"
    uint32_t size;
    uint64_t hash; // of the contents
} coop_file;

typedef struct {
    coop_file *files;
    int count;
    uint32_t total_size;
} coop_file_list;

void coop_files_clear(coop_file_list *list);

/**
 * @return Whether a file may travel between the players under this path. Only paths into the
 *         campaigns and community folders pass, and only to kinds of file the game reads
 */
int coop_files_path_is_allowed(const char *path);

/**
 * Lists the files the loaded city uses that did not come with the game. Reads all of them.
 * @param list Cleared first
 */
void coop_files_collect(coop_file_list *list);

/**
 * @return Whether both lists name the same files with the same contents
 */
int coop_files_are_same(const coop_file_list *a, const coop_file_list *b);

/**
 * @return The size of the list as it travels between the players
 */
size_t coop_files_list_size(const coop_file_list *list);

void coop_files_write_list(buffer *buf, const coop_file_list *list);

/**
 * Reads a list that cannot be trusted
 * @param list Cleared first, and left empty on failure
 * @return Whether the whole buffer held a list that may be acted on
 */
int coop_files_read_list(buffer *buf, coop_file_list *list);

typedef enum {
    COOP_FILES_COMPLETE,    // nothing to fetch
    COOP_FILES_MISSING,     // the wanted files are needed
    COOP_FILES_DIFFERENT    // this player has another campaign under the same name
} coop_files_state;

/**
 * Compares the host's files with this player's. A community file this player already has is
 * kept, whatever is in it. A campaign has to match.
 * @param wanted Room for one byte per file, set for those that are needed
 * @param first Set to the place in the list of the first file that is missing or different
 * @param others Set to how many more things are missing, a campaign counting as one
 */
coop_files_state coop_files_check(const coop_file_list *list, uint8_t *wanted, int *first, int *others);

/**
 * What a player would look for to get a file: the campaign it is part of, or else its path
 * @param name Room for COOP_FILES_MAX_PATH bytes
 */
void coop_files_get_name(const coop_file_list *list, int index, char *name);

typedef enum {
    COOP_FILES_SEND_FAILED,
    COOP_FILES_SEND_PIECE,  // there is a piece to pass on
    COOP_FILES_SEND_DONE    // every wanted file has been handed out
} coop_files_send_result;

/**
 * Gets ready to hand out the wanted files, one after the other in the list's order
 * @param list Kept in use until the sending ends
 * @param wanted One byte per file, copied
 */
int coop_files_send_start(const coop_file_list *list, const uint8_t *wanted);

/**
 * @param index Set to the place in the list of the file the piece belongs to
 * @param data Room for COOP_FILES_CHUNK_SIZE bytes
 * @param size Set to the piece's length, which is 0 only for an empty file
 */
coop_files_send_result coop_files_send_next(int *index, uint8_t *data, size_t *size);

void coop_files_send_stop(void);

/**
 * @return How much of the wanted files has been handed out, from 0 to 100
 */
int coop_files_send_percent(void);

/**
 * Gets ready to receive the wanted files, which then come one after the other in the list's order.
 * Nothing shows up where the game looks for it until every one of them has arrived intact.
 * @param list Kept in use until the receiving ends
 * @param wanted One byte per file, copied
 * @return Whether receiving can go ahead
 */
int coop_files_receive_start(const coop_file_list *list, const uint8_t *wanted);

typedef enum {
    COOP_FILES_RECEIVE_FAILED,  // everything received has been thrown away
    COOP_FILES_RECEIVE_MORE,
    COOP_FILES_RECEIVE_DONE     // every file is in place
} coop_files_receive_result;

/**
 * Takes the next piece of a file
 * @param index The file's place in the list
 */
coop_files_receive_result coop_files_receive(int index, const uint8_t *data, size_t size);

/**
 * Stops receiving and removes what has not been put in place. Safe to call at any time.
 */
void coop_files_receive_stop(void);

/**
 * @return How much of the wanted files has arrived, from 0 to 100
 */
int coop_files_receive_percent(void);

#endif // NET_COOP_FILES_H
