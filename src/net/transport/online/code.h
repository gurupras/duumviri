#ifndef NET_ONLINE_CODE_H
#define NET_ONLINE_CODE_H

/**
 * @file
 * The code a host reads to the guest: two characters naming a room on the play server, which the
 * server gives out, then four that only the two games know. Three name the room, shown as "K7Q-94MX".
 */

#define CODE_SECRET_SIZE 5 // four characters and the terminating 0
#define CODE_TEXT_SIZE 9 // "K7Q-94MX"
#define CODE_ROOMS 32768

/**
 * Makes a new secret
 * @return Whether the system gave random numbers
 */
int code_new_secret(char secret[CODE_SECRET_SIZE]);

void code_format(int room, const char *secret, char text[CODE_TEXT_SIZE]);

/**
 * Reads a code as a person typed it: case, spaces and dashes do not matter, O stands for 0 and
 * I and L for 1
 * @return Whether it is a code
 */
int code_parse(const char *text, int *room, char secret[CODE_SECRET_SIZE]);

#endif // NET_ONLINE_CODE_H
