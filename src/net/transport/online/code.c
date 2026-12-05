#include "code.h"

#include "net/transport/online/random.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ROOM_LENGTH 3
#define CODE_LENGTH (ROOM_LENGTH + CODE_SECRET_SIZE - 1)

static const char ALPHABET[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"; // no I, L, O or U

int code_new_secret(char secret[CODE_SECRET_SIZE])
{
    uint8_t random[CODE_SECRET_SIZE - 1];
    if (!net_random_bytes(random, sizeof(random))) {
        return 0;
    }
    for (int i = 0; i < CODE_SECRET_SIZE - 1; i++) {
        secret[i] = ALPHABET[random[i] % 32]; // 256 is a multiple of 32, so all are as likely
    }
    secret[CODE_SECRET_SIZE - 1] = 0;
    return 1;
}

void code_format(int room, const char *secret, char text[CODE_TEXT_SIZE])
{
    snprintf(text, CODE_TEXT_SIZE, "%c%c%c-%.4s", ALPHABET[room / 1024 % 32], ALPHABET[room / 32 % 32],
        ALPHABET[room % 32], secret);
}

static int value_of(char c)
{
    if (c >= 'a' && c <= 'z') {
        c = (char) (c - 'a' + 'A');
    }
    if (c == 'O') {
        c = '0';
    } else if (c == 'I' || c == 'L') {
        c = '1';
    }
    const char *found = c ? strchr(ALPHABET, c) : 0;
    return found ? (int) (found - ALPHABET) : -1;
}

int code_parse(const char *text, int *room, char secret[CODE_SECRET_SIZE])
{
    int values[CODE_LENGTH];
    int count = 0;
    for (; *text; text++) {
        if (*text == ' ' || *text == '-') {
            continue;
        }
        int value = value_of(*text);
        if (value < 0 || count == CODE_LENGTH) {
            return 0;
        }
        values[count++] = value;
    }
    if (count != CODE_LENGTH) {
        return 0;
    }
    *room = values[0] * 1024 + values[1] * 32 + values[2];
    for (int i = 0; i < CODE_SECRET_SIZE - 1; i++) {
        secret[i] = ALPHABET[values[ROOM_LENGTH + i]];
    }
    secret[CODE_SECRET_SIZE - 1] = 0;
    return 1;
}
