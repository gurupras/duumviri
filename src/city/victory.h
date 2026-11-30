#ifndef CITY_VICTORY_H
#define CITY_VICTORY_H

enum {
    VICTORY_STATE_LOST = -1,
    VICTORY_STATE_NONE = 0,
    VICTORY_STATE_WON = 1
};

void city_victory_reset(void);

void city_victory_force_win(void);

void city_victory_force_lose(void);

int city_victory_state(void);

/** Whether the city was won and the player has yet to accept or to continue governing */
int city_victory_awaits_decision(void);

/** Accepts the victory: the mission ends with the next tick */
void city_victory_accept(void);

/** Whether the city stands still: a victory is to be decided on, or the mission is over */
int city_victory_holds_city(void);

void city_victory_check(void);

/** Shows the decision or the end of the mission again, for a player who has been left to choose */
void city_victory_show_pending(void);

void city_victory_update_months_to_govern(void);

void city_victory_continue_governing(int months);

void city_victory_stop_governing(void);

int city_victory_has_won(void);

#endif // CITY_VICTORY_H
