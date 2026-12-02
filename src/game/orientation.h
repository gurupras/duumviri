#ifndef GAME_ORIENTATION_H
#define GAME_ORIENTATION_H

void game_orientation_rotate_left(void);

void game_orientation_rotate_right(void);

/**
 * The player asks to look from another side. Where each player turns their own view only this
 * machine turns; otherwise the map turns for everyone, through a command
 */
void game_orientation_request(int orientation);

#endif // GAME_ORIENTATION_H
