#ifndef GAME_SPEED_H
#define GAME_SPEED_H

#define TOTAL_GAME_SPEEDS 13  
int game_speed_get_index(int speed);
int game_speed_get_speed(int index);
/** In a shared city windows, dragging and scrolling do not stop time */
void game_speed_set_shared(int shared);

int game_speed_get_elapsed_ticks(void);

#endif // GAME_SPEED_H
