#ifndef GAME_CHEATS_H
#define GAME_CHEATS_H

#include <stdint.h>

#define MAX_COMMAND_SIZE 64

/** The cheats that change the city, which go through GAME_COMMAND_CHEAT */
typedef enum {
    GAME_CHEAT_TREASURY, // a little money for an empty treasury (Alt+C)
    GAME_CHEAT_WIN, // Alt+V
    GAME_CHEAT_ENEMY_ARMY, // Alt+K on a message
    GAME_CHEAT_ADD_MONEY, // amount
    GAME_CHEAT_INVASION, // invasion type, size, invasion point (8 = any)
    GAME_CHEAT_ADVANCE_YEAR,
    GAME_CHEAT_BLESSING, // god, or GOD_ALL
    GAME_CHEAT_CURSE, // god or GOD_ALL, 0 (small) or 1 (large)
    GAME_CHEAT_KILL_ALL,
    GAME_CHEAT_FINISH_MONUMENTS,
    GAME_CHEAT_MONUMENT_PHASE, // phase
    GAME_CHEAT_UNLOCK_BUILDINGS,
    GAME_CHEAT_INCITE_RIOT,
    GAME_CHEAT_FIREPROOF,
    GAME_CHEAT_CLIMATE, // climate
    GAME_CHEAT_DESTROY_BUILDING, // building id, 0 (collapse), 1 (fire), 2 (no rubble) or 3 (earthquake)
    GAME_CHEAT_MONUMENT_RESOURCES, // building type, stage (from 1), resource, amount
    // these set something that saved games do not hold, so no co-op game can use them
    GAME_CHEAT_FILL_MARKETS,
    GAME_CHEAT_UNLOCK_LEGIONS,
    GAME_CHEAT_NO_LEGION_CONSUMPTION,
    GAME_CHEAT_NO_INVASIONS,
    GAME_CHEAT_MAX
} game_cheat_type;

#define GAME_CHEAT_VALUES 4

/**
 * Applies a cheat to the city, for GAME_COMMAND_CHEAT
 * @param shared Whether the city is shared with another player
 * @return 1 if it was applied, 0 if it was refused
 */
int game_cheat_execute(int cheat, const int *values, int shared);

void game_cheat_activate(void);

int game_cheat_tooltip_enabled(void);

void game_cheat_money(void);

void game_cheat_victory(void);

/**
 * Does nothing, just set breakpoint in implementation and call it with alt + b
 */
void game_cheat_breakpoint(void);

void game_cheat_console(void);

void game_cheat_parse_command(uint8_t *command);

int game_cheat_extra_legions(void);

int game_cheat_disabled_legions_consumption(void);

int game_cheat_disabled_invasions(void);

void game_cheat_show_custom_events(uint8_t *args);

void game_cheat_show_editor(uint8_t *args);

int game_cheat_filled_markets(void);
void game_cheat_reset_markets_filled(void);

#endif // GAME_CHEATS_H
