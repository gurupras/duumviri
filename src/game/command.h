#ifndef GAME_COMMAND_H
#define GAME_COMMAND_H

#include "building/construction.h"

#include <stdint.h>

/**
 * Commands are the way a player changes the city.
 *
 * The interface describes what the player decided as a command instead of changing the city
 * itself, so that in a co-op game every machine can apply the same commands at the same tick.
 * Arguments are absolute values, never "one more" or "toggle", and every one is checked when
 * the command is applied, because the city may have changed since the player made the choice.
 */
typedef enum {
    GAME_COMMAND_SET_TAX_RATE, // percentage
    GAME_COMMAND_SET_WAGES, // denarii
    GAME_COMMAND_SET_LABOR_PRIORITY, // labor category, priority (0 = none)
    GAME_COMMAND_SET_SALARY_RANK, // rank
    GAME_COMMAND_DONATE_TO_CITY, // amount, limited to the savings that can be spent
    GAME_COMMAND_SEND_GIFT, // gift size
    GAME_COMMAND_HOLD_FESTIVAL, // god, festival size
    GAME_COMMAND_REFRESH_CITY_FIGURES, // recalculates what the advisors report, and reallocates workers
    GAME_COMMAND_REFRESH_ADVISOR, // advisor_type: recalculates what only that advisor reports
    GAME_COMMAND_SORT_MESSAGES, // newest first, as the message list shows them
    GAME_COMMAND_CHECK_DEPOT_ORDER, // depot building id: completes the order and drops storages that refuse it
    GAME_COMMAND_SET_STOCKPILED, // resource, 0 or 1
    GAME_COMMAND_SET_INDUSTRY_MOTHBALLED, // resource, 0 or 1
    GAME_COMMAND_SET_IMPORTING, // resource, 0 or 1
    GAME_COMMAND_SET_EXPORTING, // resource, 0 or 1
    GAME_COMMAND_SET_IMPORT_OVER, // resource, amount kept in store by importing, 0 to 100
    GAME_COMMAND_SET_EXPORT_OVER, // resource, amount kept in store when exporting, 0 to 100
    GAME_COMMAND_SET_TRADE_POLICY, // trade_policy_type, trade_policy; costs money
    GAME_COMMAND_OPEN_TRADE_ROUTE, // empire city id; costs money and maybe goods
    GAME_COMMAND_DISPATCH_REQUEST, // scenario request id: sends the goods or money asked for
    GAME_COMMAND_DISPATCH_TROOPS, // sends the legions on empire service to the distant battle
    GAME_COMMAND_SET_EMPIRE_SERVICE, // formation id of a legion, 0 or 1
    GAME_COMMAND_MARK_MESSAGE_READ, // message sequence number
    GAME_COMMAND_DELETE_MESSAGE, // message sequence number
    GAME_COMMAND_DELETE_MESSAGES, // game_command_message_set
    GAME_COMMAND_SET_BUILDING_MOTHBALLED, // building id, 0 or 1
    GAME_COMMAND_SET_STORAGE_STATE, // warehouse or granary id, pair of resource and building_storage_state
    GAME_COMMAND_SET_STORAGE_ALL_STATES, // warehouse or granary id, 0 (accept nothing) or 1 (accept all)
    GAME_COMMAND_SET_STORAGE_QUANTITY, // warehouse or granary id, pair of resource and building_storage_quantity
    GAME_COMMAND_SET_STORAGE_PERMISSION, // warehouse or granary id, pair of permission and blocked (0 or 1)
    GAME_COMMAND_SET_STORAGE_EMPTY_ALL, // warehouse or granary id, 0 or 1
    GAME_COMMAND_SET_DISTRIBUTION_GOOD, // distributing building id, pair of resource and accepted (0 or 1)
    GAME_COMMAND_SET_DISTRIBUTION_ALL, // distributing building id, 0 or 1
    GAME_COMMAND_SET_BUILDING_STOCKPILING, // raw material producer id, 0 or 1
    GAME_COMMAND_SET_ROADBLOCK_PERMISSION, // roadblock id, pair of roadblock_permission and allowed (0 or 1)
    GAME_COMMAND_SET_ROADBLOCK_ALL, // roadblock id, 0 (allow nobody) or 1 (allow all)
    GAME_COMMAND_SET_DOCK_ROUTE, // dock id, pair of trade route and allowed (0 or 1)
    GAME_COMMAND_SET_BARRACKS_PRIORITY, // barracks or grand temple of Mars id, barracks_priority
    GAME_COMMAND_SET_BARRACKS_DELIVERY, // barracks or grand temple of Mars id, 0 or 1
    GAME_COMMAND_MOVE_LEGION, // legion formation id, grid offset
    GAME_COMMAND_RETURN_LEGION_HOME, // legion formation id, or 0 for every legion away from its fort
    GAME_COMMAND_RETURN_LEGION_TO_STANDARD, // legion formation id, or 0 for every legion that can
    GAME_COMMAND_SET_LEGION_LAYOUT, // legion formation id, formation layout
    GAME_COMMAND_BUILD, // game_command_build_arg: builds, clears or repairs what a player dragged out
    GAME_COMMAND_SET_MAP_ORIENTATION, // direction at the top of the screen: 0, 2, 4 or 6
    GAME_COMMAND_PASTE_BUILDING_SETTINGS, // building id, then the packed settings
    GAME_COMMAND_SET_DEPOT_RESOURCE, // depot id, resource
    GAME_COMMAND_SET_DEPOT_SOURCE, // depot id, warehouse or granary id, or 0 for none
    GAME_COMMAND_SET_DEPOT_DESTINATION, // depot id, warehouse or granary id, or 0 for none
    GAME_COMMAND_SET_DEPOT_CONDITION, // depot id, order_condition_type
    GAME_COMMAND_SET_DEPOT_THRESHOLD, // depot id, amount in steps of 4
    GAME_COMMAND_ACCEPT_VICTORY, // the mission ends
    GAME_COMMAND_CONTINUE_GOVERNING, // months: 24 or 60
    GAME_COMMAND_SET_PAUSED, // 0 or 1
    GAME_COMMAND_SET_SPEED, // one of game_speeds, in percent
    GAME_COMMAND_CHEAT, // game_cheat_type, then its values
    GAME_COMMAND_SET_CITY_MINT_OUTPUT, // building id, resource: denarii or gold; the progress is lost
    GAME_COMMAND_ADD_MONUMENT_MODULE, // grand temple or pantheon id, module: 1 or 2
    GAME_COMMAND_RECALL_DEPOT_CART, // figure id of the cart pusher
    GAME_COMMAND_HOLD_GAMES, // games id
    GAME_COMMAND_PLACE_RACE_BET, // race horse, amount from the personal savings
    GAME_COMMAND_UNDO, // in a shared city: takes back the last build of the player who gives it
    GAME_COMMAND_MAX
} game_command_type;

#define GAME_COMMAND_MAX_ARGS 7

typedef enum {
    GAME_COMMAND_BUILD_TYPE, // building_type, which the build menu must offer at the time
    GAME_COMMAND_BUILD_START, // grid offset where the drag started
    GAME_COMMAND_BUILD_END, // grid offset where it ended, which is where a single building goes
    GAME_COMMAND_BUILD_ROTATION, // 0 to 3
    GAME_COMMAND_BUILD_VARIANT, // which of the building's looks
    GAME_COMMAND_BUILD_ROAD_ORIENTATION, // 1 or 2; in a city where each turns their own view, GAME_COMMAND_PAIR(side looked from / 2, 1 or 2)
    GAME_COMMAND_BUILD_CONFIRMED // building_construction_question the player said yes to
} game_command_build_arg;

// Two small non-negative values in one argument
#define GAME_COMMAND_PAIR(first, second) ((first) * 256 + (second))

typedef enum {
    GAME_COMMAND_MESSAGES_COMMON, // all but the scenario's own messages
    GAME_COMMAND_MESSAGES_READ
} game_command_message_set;

typedef struct {
    int32_t type;
    int32_t args[GAME_COMMAND_MAX_ARGS];
    int32_t from_guest; // in a co-op game, whether the player who joined gave it
} game_command;

/**
 * Applies a command to the city
 * @return 1 if it was applied, 0 if it was refused, in which case the city is left unchanged
 */
int game_command_execute(const game_command *command);

/**
 * Applies a command another player gave, which changes the city in the same way but keeps
 * what only that player has to be told off this screen
 */
int game_command_execute_for_other(const game_command *command);

/**
 * Whether only the host of a co-op game may give this command, as it decides about the mission
 */
int game_command_is_host_only(game_command_type type);

/**
 * Hands over a command the local player has made. It is applied right away. The caller must
 * not rely on it having been applied: in a co-op game it will be applied at a later tick.
 */
void game_command_issue(game_command_type type, int arg0, int arg1);

/** @return Whether this player has a last build to undo */
int game_command_can_undo(void);

/**
 * Undoes this player's last build, if there is one: at once alone, and by a command in a shared city
 */
void game_command_issue_undo(void);

/** Pauses the city, or lets it run again */
void game_command_issue_toggle_pause(void);

/** Moves the game speed one step up or down */
void game_command_issue_speed_step(int faster);

/** Issues the build command for an order, in the same way as game_command_issue() */
void game_command_issue_build(const building_construction_order *order);

/**
 * Issues the command that pastes the settings this player copied, if they suit the building,
 * and tells the player whether they do
 */
void game_command_issue_paste(int building_id);

/** Issues a cheat; values holds GAME_CHEAT_VALUES numbers, or is 0 if the cheat takes none */
void game_command_issue_cheat(int cheat, const int *values);

/** Whether commands are passed on to be applied later, as they are in a co-op game */
int game_command_is_passed_on(void);

/**
 * Makes game_command_issue() pass commands to the handler instead of applying them.
 * A handler of 0 goes back to applying them right away.
 */
void game_command_set_handler(void (*handler)(const game_command *command));

#endif // GAME_COMMAND_H
