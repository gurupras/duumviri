#ifndef GAME_ORIENTATION_H
#define GAME_ORIENTATION_H

void game_orientation_rotate_left(void);

void game_orientation_rotate_right(void);

/**
 * Draws the map as seen from the given side, with the camera where it is and without telling the
 * player. Only for a city where each player turns their own view, as only this machine turns
 */
void game_orientation_face(int orientation);

/**
 * The player asks to look from another side. Where each player turns their own view only this
 * machine turns; otherwise the map turns for everyone, through a command
 */
void game_orientation_request(int orientation);

#endif // GAME_ORIENTATION_H
