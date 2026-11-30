#include "coop_name.h"

#include "core/config.h"
#include "core/encoding.h"
#include "core/string.h"
#include "game/settings.h"
#include "graphics/font.h"
#include "graphics/text.h"

#include <stdio.h>
#include <string.h>

#define PLACEHOLDER "<name>"
#define MAX_NAME_WIDTH 180 // more than this crowds out the words around it
#define MIN_NAME_WIDTH 60
#define ELLIPSIS_ROOM 4
#define TEXT_LENGTH 300

// Keeps what can be drawn of at most COOP_NAME_LENGTH - 1 bytes, in whole characters,
// without spaces at either end
static void keep_drawable(uint8_t *name, const uint8_t *text)
{
    const font_definition *font = font_definition_for(FONT_NORMAL_BLACK);
    int length = 0;
    int end = 0; // length up to the last character that is not a space
    int i = 0;
    while (i < COOP_NAME_LENGTH - 1 && text[i]) {
        int num_bytes = 1;
        // '$' and '@' mean something to the text drawing
        if (text[i] != ' ') {
            if (text[i] < ' ' || text[i] == '$' || text[i] == '@') {
                i++;
                continue;
            }
            int letter = font_letter_id(font, &text[i], &num_bytes);
            // half a character at the end would make drawing read past it
            if (num_bytes > 1 && !text[i + 1]) {
                break;
            }
            if (letter < 0) {
                i += num_bytes;
                continue;
            }
        } else if (!length) {
            i++;
            continue;
        }
        if (length + num_bytes > COOP_NAME_LENGTH - 1) {
            break;
        }
        for (int byte = 0; byte < num_bytes; byte++) {
            name[length++] = text[i++];
        }
        if (name[length - 1] != ' ' || num_bytes > 1) {
            end = length;
        }
    }
    name[end] = 0;
}

// The number of bytes of the UTF-8 character at the start, or 0 if there is no whole, usable one
static int utf8_character_length(const uint8_t *text, int available)
{
    int length;
    if (text[0] < 0x80) {
        return text[0] >= ' ' && text[0] != 0x7f;
    } else if (text[0] >= 0xc2 && text[0] <= 0xdf) {
        length = 2;
    } else if ((text[0] & 0xf0) == 0xe0) {
        length = 3;
    } else {
        return 0; // no font has anything longer
    }
    if (length > available) {
        return 0;
    }
    for (int i = 1; i < length; i++) {
        if ((text[i] & 0xc0) != 0x80) {
            return 0;
        }
    }
    // an accent on its own: the sender writes accented letters as one character
    if (text[0] == 0xcc || (text[0] == 0xcd && text[1] < 0xb0)) {
        return 0;
    }
    return length;
}

void coop_name_read(uint8_t *name, const char *wire)
{
    const uint8_t *input = (const uint8_t *) wire;
    uint8_t text[COOP_NAME_WIRE_SIZE] = { 0 };
    int length = 0;
    int available = COOP_NAME_WIRE_SIZE - 1;
    for (int i = 0; i < available && input[i];) {
        int num_bytes = utf8_character_length(&input[i], available - i);
        if (!num_bytes) {
            i++;
            continue;
        }
        char character[4] = { 0 };
        memcpy(character, &input[i], num_bytes);
        i += num_bytes;
        uint8_t converted[8] = { 0 };
        encoding_from_utf8(character, converted, sizeof(converted));
        // what the game's characters lack comes out as a question mark: leave it out instead
        if (converted[0] == '?' && character[0] != '?') {
            continue;
        }
        for (int c = 0; converted[c] && length < COOP_NAME_WIRE_SIZE - 1; c++) {
            text[length++] = converted[c];
        }
    }
    keep_drawable(name, text);
}

void coop_name_write(char *wire, const uint8_t *name)
{
    memset(wire, 0, COOP_NAME_WIRE_SIZE);
    encoding_to_utf8(name, wire, COOP_NAME_WIRE_SIZE, 0);
}

void coop_name_get_own(uint8_t *name)
{
    char wire[COOP_NAME_WIRE_SIZE] = { 0 };
    snprintf(wire, sizeof(wire), "%s", config_get_string(CONFIG_STRING_COOP_NAME));
    coop_name_read(name, wire);
    if (!*name) {
        keep_drawable(name, setting_player_name());
    }
}

void coop_name_set_own(const uint8_t *name)
{
    uint8_t cleaned[COOP_NAME_LENGTH];
    char wire[COOP_NAME_WIRE_SIZE];
    keep_drawable(cleaned, name);
    coop_name_write(wire, cleaned);
    config_set_string(CONFIG_STRING_COOP_NAME, wire);
}

const uint8_t *coop_name_text(translation_key named, translation_key unnamed, const uint8_t *name, int line_width)
{
    static uint8_t text[TEXT_LENGTH];
    const char *wording = (const char *) translation_for(named);
    const char *place = strstr(wording, PLACEHOLDER);
    if (!*name || !place) {
        return translation_for(unnamed);
    }
    int before = (int) (place - wording);
    const char *after = place + strlen(PLACEHOLDER);
    int width = MAX_NAME_WIDTH;
    if (line_width) {
        snprintf((char *) text, sizeof(text), "%.*s%s", before, wording, after);
        int room = line_width - text_get_width(text, FONT_NORMAL_BLACK);
        if (room < width) {
            width = room > MIN_NAME_WIDTH ? room : MIN_NAME_WIDTH;
        }
    }
    uint8_t shortened[COOP_NAME_LENGTH + ELLIPSIS_ROOM] = { 0 };
    string_copy(name, shortened, COOP_NAME_LENGTH);
    text_ellipsize(shortened, FONT_NORMAL_BLACK, width);
    snprintf((char *) text, sizeof(text), "%.*s%s%s", before, wording, (const char *) shortened, after);
    return text;
}
