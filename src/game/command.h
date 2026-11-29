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
    GAME_COMMAND_BUILD, // game_command_build_arg: builds, clears or repairs what a player dragged out
    GAME_COMMAND_MAX
} game_command_type;

#define GAME_COMMAND_MAX_ARGS 7

typedef enum {
    GAME_COMMAND_BUILD_TYPE, // building_type, which the build menu must offer at the time
    GAME_COMMAND_BUILD_START, // grid offset where the drag started
    GAME_COMMAND_BUILD_END, // grid offset where it ended, which is where a single building goes
    GAME_COMMAND_BUILD_ROTATION, // 0 to 3
    GAME_COMMAND_BUILD_VARIANT, // which of the building's looks
    GAME_COMMAND_BUILD_ROAD_ORIENTATION, // 1 or 2
    GAME_COMMAND_BUILD_CONFIRMED // building_construction_question the player said yes to
} game_command_build_arg;

typedef enum {
    GAME_COMMAND_MESSAGES_COMMON, // all but the scenario's own messages
    GAME_COMMAND_MESSAGES_READ
} game_command_message_set;

typedef struct {
    int32_t type;
    int32_t args[GAME_COMMAND_MAX_ARGS];
} game_command;

/**
 * Applies a command to the city
 * @return 1 if it was applied, 0 if it was refused, in which case the city is left unchanged
 */
int game_command_execute(const game_command *command);

/**
 * Hands over a command the local player has made. It is applied right away. The caller must
 * not rely on it having been applied: in a co-op game it will be applied at a later tick.
 */
void game_command_issue(game_command_type type, int arg0, int arg1);

/** Issues the build command for an order, in the same way as game_command_issue() */
void game_command_issue_build(const building_construction_order *order);

/**
 * Makes game_command_issue() pass commands to the handler instead of applying them.
 * A handler of 0 goes back to applying them right away.
 */
void game_command_set_handler(void (*handler)(const game_command *command));

#endif // GAME_COMMAND_H
