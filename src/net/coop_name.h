#ifndef NET_COOP_NAME_H
#define NET_COOP_NAME_H

#include "translation/translation.h"

#include <stdint.h>

/**
 * @file
 * The names the two players of a co-op game see each other by.
 *
 * A name travels and is kept in the settings as UTF-8, as the two may play in different languages.
 * What comes out here is in the game's own characters, only ones its font can draw, terminated,
 * with no space at either end, and may be empty.
 */

#define COOP_NAME_LENGTH 32 // in the game's characters, with the terminator
#define COOP_NAME_WIRE_SIZE 64 // in UTF-8, with the terminator

/**
 * This player's name: the one chosen for co-op, or else the player name setting
 * @param name Room for COOP_NAME_LENGTH characters
 */
void coop_name_get_own(uint8_t *name);

/**
 * Sets the name chosen for co-op. An empty one goes back to the player name setting.
 */
void coop_name_set_own(const uint8_t *name);

/**
 * @param wire Room for COOP_NAME_WIRE_SIZE bytes, all of which are written
 * @param name A name as returned by the other functions here
 */
void coop_name_write(char *wire, const uint8_t *name);

/**
 * Reads a name that cannot be trusted, such as one the other player sent
 * @param name Room for COOP_NAME_LENGTH characters
 * @param wire COOP_NAME_WIRE_SIZE bytes, whatever is in them
 */
void coop_name_read(uint8_t *name, const char *wire);

/**
 * Puts a name where a translation says "<name>", cutting a name that is too wide short
 * @param named The wording with a name in it
 * @param unnamed The wording to use for an empty name
 * @param name A name as returned by the other functions here
 * @param line_width The width the whole has to fit in, in normal font, or 0 for text that wraps
 * @return The text, which the next call overwrites
 */
const uint8_t *coop_name_text(translation_key named, translation_key unnamed, const uint8_t *name, int line_width);

#endif // NET_COOP_NAME_H
