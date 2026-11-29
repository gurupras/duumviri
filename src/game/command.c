#include "command.h"

#include "building/building.h"
#include "building/count.h"
#include "building/house_population.h"
#include "building/menu.h"
#include "building/monument.h"
#include "building/storage.h"
#include "city/constants.h"
#include "city/culture.h"
#include "city/emperor.h"
#include "city/festival.h"
#include "city/finance.h"
#include "city/gods.h"
#include "city/houses.h"
#include "city/labor.h"
#include "city/message.h"
#include "city/migration.h"
#include "city/military.h"
#include "city/ratings.h"
#include "city/request.h"
#include "city/resource.h"
#include "city/trade_policy.h"
#include "city/victory.h"
#include "empire/city.h"
#include "figure/formation.h"
#include "figure/formation_legion.h"
#include "game/resource.h"
#include "map/grid.h"
#include "scenario/request.h"
#include "widget/minimap.h"

#define LABOR_CATEGORIES 9
#define SALARY_RANKS 11
#define MAX_TAX_PERCENTAGE 25
#define MAX_WAGES 100
#define MAX_TRADE_THRESHOLD 100
#define MAX_BUILD_ROTATION 3
#define MAX_BUILD_VARIANT 63

static void (*issue_handler)(const game_command *command);

static int is_between(int value, int min, int max)
{
    return value >= min && value <= max;
}

static int set_tax_rate(int percentage)
{
    if (!is_between(percentage, 0, MAX_TAX_PERCENTAGE)) {
        return 0;
    }
    city_finance_set_tax_percentage(percentage);
    city_finance_estimate_taxes();
    city_finance_calculate_totals();
    return 1;
}

static int set_wages(int wages)
{
    if (!is_between(wages, 0, MAX_WAGES)) {
        return 0;
    }
    city_labor_set_wages(wages);
    city_finance_estimate_wages();
    city_finance_calculate_totals();
    return 1;
}

static int set_labor_priority(int category, int priority)
{
    if (!is_between(category, 0, LABOR_CATEGORIES - 1) ||
        !is_between(priority, 0, city_labor_max_selectable_priority(category))) {
        return 0;
    }
    city_labor_set_priority(category, priority);
    return 1;
}

static int set_salary_rank(int rank)
{
    if (!is_between(rank, 0, SALARY_RANKS - 1) || city_victory_has_won()) {
        return 0;
    }
    city_emperor_set_salary_rank(rank);
    city_finance_update_salary();
    city_ratings_update_favor_explanation();
    return 1;
}

static int donate_to_city(int amount)
{
    if (amount < 0 || city_emperor_spendable_savings() < 0) {
        return 0;
    }
    city_emperor_set_donation_amount(amount);
    city_emperor_donate_savings_to_city();
    return 1;
}

static int hold_festival(int god, int size)
{
    if (!is_between(god, 0, MAX_GODS - 1) || !is_between(size, FESTIVAL_SMALL, FESTIVAL_GRAND) ||
        (size == FESTIVAL_GRAND && city_festival_out_of_wine()) ||
        city_finance_out_of_money() || city_festival_is_planned()) {
        return 0;
    }
    city_festival_schedule(god, size);
    return 1;
}

static int refresh_city_figures(void)
{
    city_labor_allocate_workers();

    city_finance_estimate_taxes();
    city_finance_estimate_wages();
    city_finance_update_interest();
    city_finance_update_salary();
    city_finance_calculate_totals();

    city_migration_determine_no_immigration_cause();

    city_houses_calculate_culture_demands();
    city_culture_update_coverage();

    city_resource_calculate_food_stocks_and_supply_wheat();
    formation_calculate_figures();

    city_ratings_update_explanations();
    return 1;
}

static int refresh_advisor(int advisor)
{
    switch (advisor) {
        case ADVISOR_HOUSING:
            house_population_update_room();
            return 1;
        case ADVISOR_IMPERIAL:
            city_resource_calculate_warehouse_stocks();
            city_resource_calculate_food_stocks_and_supply_wheat();
            return 1;
        case ADVISOR_ENTERTAINMENT:
            city_gods_calculate_moods(0);
            city_culture_calculate();
            return 1;
        case ADVISOR_RELIGION:
            city_gods_calculate_least_happy();
            return 1;
        default:
            return 0;
    }
}

static int sort_messages(void)
{
    city_message_sort_and_compact();
    return 1;
}

static int check_depot_order(int building_id)
{
    if (building_id <= 0 || building_id >= building_count()) {
        return 0;
    }
    building *b = building_get(building_id);
    // a depot that was just placed, or is mothballed, still takes orders
    if (b->type != BUILDING_DEPOT || (b->state != BUILDING_STATE_IN_USE &&
        b->state != BUILDING_STATE_CREATED && b->state != BUILDING_STATE_MOTHBALLED)) {
        return 0;
    }
    building_storage_check_depot_order(b);
    return 1;
}

static int is_storable_resource(int resource)
{
    return is_between(resource, RESOURCE_MIN, RESOURCE_MAX - 1) && resource_is_storable(resource);
}

static int set_stockpiled(int resource, int stockpiled)
{
    if (!is_storable_resource(resource) || !is_between(stockpiled, 0, 1)) {
        return 0;
    }
    if (city_resource_is_stockpiled(resource) != stockpiled) {
        city_resource_toggle_stockpiled(resource);
    }
    return 1;
}

static int set_industry_mothballed(int resource, int mothballed)
{
    if (!is_between(resource, RESOURCE_MIN, RESOURCE_MAX - 1) || !is_between(mothballed, 0, 1) ||
        building_count_total(resource_get_data(resource)->industry) <= 0) {
        return 0;
    }
    if (city_resource_is_mothballed(resource) != mothballed) {
        city_resource_toggle_mothballed(resource);
    }
    return 1;
}

static int set_trading(int resource, resource_trade_status direction, int enabled)
{
    if (!is_storable_resource(resource) || !is_between(enabled, 0, 1)) {
        return 0;
    }
    int possible = direction == TRADE_STATUS_IMPORT ?
        empire_can_import_resource(resource) : empire_can_export_resource(resource);
    if (enabled && !possible) {
        return 0;
    }
    if (((city_resource_trade_status(resource) & direction) != 0) != enabled) {
        // also clears a direction that is no longer possible
        city_resource_cycle_trade_status(resource, direction);
    }
    return 1;
}

static int set_trade_threshold(int resource, resource_trade_status direction, int amount)
{
    if (!is_storable_resource(resource) || !is_between(amount, 0, MAX_TRADE_THRESHOLD)) {
        return 0;
    }
    if (direction == TRADE_STATUS_IMPORT) {
        city_resource_change_import_over(resource, amount - city_resource_import_over(resource));
    } else {
        city_resource_change_export_over(resource, amount - city_resource_export_over(resource));
    }
    return 1;
}

static int set_trade_policy(int type, int policy)
{
    if (!is_between(type, LAND_TRADE_POLICY, SEA_TRADE_POLICY) ||
        !is_between(policy, TRADE_POLICY_1, TRADE_POLICY_3) ||
        // choosing the policy already in force would only charge for it again
        policy == (int) city_trade_policy_get(type) ||
        !building_monument_working(type == LAND_TRADE_POLICY ? BUILDING_CARAVANSERAI : BUILDING_LIGHTHOUSE)) {
        return 0;
    }
    city_trade_policy_set(type, policy);
    city_finance_process_sundry(TRADE_POLICY_COST);
    return 1;
}

static int open_trade_route(int city_id)
{
    if (city_id < 0 || city_id >= empire_city_get_array_size()) {
        return 0;
    }
    const empire_city *city = empire_city_get(city_id);
    if (!city->in_use || city->type != EMPIRE_CITY_TRADE || city->is_open ||
        !empire_city_has_route_resources(city_id)) {
        return 0;
    }
    empire_city_open_trade(city_id, 1);
    building_menu_update();
    return 1;
}

static int dispatch_request(int request_id)
{
    if (request_id < 0 || request_id >= (int) scenario_request_count_total() ||
        !scenario_request_can_comply(request_id)) {
        return 0;
    }
    scenario_request_dispatch(request_id);
    return 1;
}

static int dispatch_troops(void)
{
    if (!city_request_has_troop_request() ||
        city_request_get_status(0) != CITY_REQUEST_STATUS_CONFIRM_SEND_LEGIONS) {
        return 0;
    }
    formation_legions_dispatch_to_distant_battle();
    city_military_clear_empire_service_legions();
    return 1;
}

static int set_empire_service(int formation_id, int serving)
{
    if (formation_id <= 0 || formation_id >= formation_count() || !is_between(serving, 0, 1)) {
        return 0;
    }
    const formation *m = formation_get(formation_id);
    if (!m->in_use || !m->is_legion) {
        return 0;
    }
    if (m->empire_service != serving) {
        formation_toggle_empire_service(formation_id);
    }
    formation_calculate_figures();
    return 1;
}

static int mark_message_read(int sequence)
{
    int id = city_message_find_by_sequence(sequence);
    if (id < 0) {
        return 0;
    }
    city_message_mark_read(id);
    return 1;
}

static int delete_message(int sequence)
{
    int id = city_message_find_by_sequence(sequence);
    if (id < 0) {
        return 0;
    }
    city_message_delete(id);
    return 1;
}

static int delete_messages(int set)
{
    if (!is_between(set, GAME_COMMAND_MESSAGES_COMMON, GAME_COMMAND_MESSAGES_READ)) {
        return 0;
    }
    for (int id = 0; id < city_message_count();) {
        const city_message *msg = city_message_get(id);
        if (set == GAME_COMMAND_MESSAGES_READ ? msg->is_read : msg->message_type != MESSAGE_CUSTOM_MESSAGE) {
            city_message_delete(id);
        } else {
            id++;
        }
    }
    return 1;
}

static int is_build_tile(int grid_offset, building_type type)
{
    if (!map_grid_is_valid_offset(grid_offset)) {
        return 0;
    }
    int x = map_grid_offset_to_x(grid_offset);
    int y = map_grid_offset_to_y(grid_offset);
    if (map_grid_offset(x, y) != grid_offset) {
        return 0;
    }
    if (map_grid_is_inside(x, y, 1)) {
        return 1;
    }
    // The first tile of a highway is a corner of two by two, which may be just off the map
    return type == BUILDING_HIGHWAY && (map_grid_is_inside(x + 1, y, 1) || map_grid_is_inside(x, y + 1, 1) ||
        map_grid_is_inside(x + 1, y + 1, 1));
}

static int build(const int32_t *args)
{
    int type = args[GAME_COMMAND_BUILD_TYPE];
    if (!is_between(type, BUILDING_NONE + 1, BUILDING_TYPE_MAX - 1) || !building_menu_is_enabled(type) ||
        !is_build_tile(args[GAME_COMMAND_BUILD_START], type) ||
        !is_build_tile(args[GAME_COMMAND_BUILD_END], type) ||
        !is_between(args[GAME_COMMAND_BUILD_ROTATION], 0, MAX_BUILD_ROTATION) ||
        !is_between(args[GAME_COMMAND_BUILD_VARIANT], 0, MAX_BUILD_VARIANT) ||
        !is_between(args[GAME_COMMAND_BUILD_ROAD_ORIENTATION], 1, 2) ||
        !is_between(args[GAME_COMMAND_BUILD_CONFIRMED], 0, BUILDING_CONSTRUCTION_ASK_MAX - 1)) {
        return 0;
    }
    building_construction_order order = {
        .type = type,
        .start_grid_offset = args[GAME_COMMAND_BUILD_START],
        .end_grid_offset = args[GAME_COMMAND_BUILD_END],
        .rotation = {
            .rotation = args[GAME_COMMAND_BUILD_ROTATION],
            .variant = args[GAME_COMMAND_BUILD_VARIANT],
            .road_orientation = args[GAME_COMMAND_BUILD_ROAD_ORIENTATION]
        },
        .confirmed = args[GAME_COMMAND_BUILD_CONFIRMED]
    };
    if (!building_construction_execute(&order)) {
        return 0;
    }
    widget_minimap_invalidate();
    return 1;
}

int game_command_execute(const game_command *command)
{
    int arg0 = command->args[0];
    int arg1 = command->args[1];
    switch (command->type) {
        case GAME_COMMAND_SET_TAX_RATE:
            return set_tax_rate(arg0);
        case GAME_COMMAND_SET_WAGES:
            return set_wages(arg0);
        case GAME_COMMAND_SET_LABOR_PRIORITY:
            return set_labor_priority(arg0, arg1);
        case GAME_COMMAND_SET_SALARY_RANK:
            return set_salary_rank(arg0);
        case GAME_COMMAND_DONATE_TO_CITY:
            return donate_to_city(arg0);
        case GAME_COMMAND_SEND_GIFT:
            return city_emperor_send_gift(arg0);
        case GAME_COMMAND_HOLD_FESTIVAL:
            return hold_festival(arg0, arg1);
        case GAME_COMMAND_REFRESH_CITY_FIGURES:
            return refresh_city_figures();
        case GAME_COMMAND_REFRESH_ADVISOR:
            return refresh_advisor(arg0);
        case GAME_COMMAND_SORT_MESSAGES:
            return sort_messages();
        case GAME_COMMAND_CHECK_DEPOT_ORDER:
            return check_depot_order(arg0);
        case GAME_COMMAND_SET_STOCKPILED:
            return set_stockpiled(arg0, arg1);
        case GAME_COMMAND_SET_INDUSTRY_MOTHBALLED:
            return set_industry_mothballed(arg0, arg1);
        case GAME_COMMAND_SET_IMPORTING:
            return set_trading(arg0, TRADE_STATUS_IMPORT, arg1);
        case GAME_COMMAND_SET_EXPORTING:
            return set_trading(arg0, TRADE_STATUS_EXPORT, arg1);
        case GAME_COMMAND_SET_IMPORT_OVER:
            return set_trade_threshold(arg0, TRADE_STATUS_IMPORT, arg1);
        case GAME_COMMAND_SET_EXPORT_OVER:
            return set_trade_threshold(arg0, TRADE_STATUS_EXPORT, arg1);
        case GAME_COMMAND_SET_TRADE_POLICY:
            return set_trade_policy(arg0, arg1);
        case GAME_COMMAND_OPEN_TRADE_ROUTE:
            return open_trade_route(arg0);
        case GAME_COMMAND_DISPATCH_REQUEST:
            return dispatch_request(arg0);
        case GAME_COMMAND_DISPATCH_TROOPS:
            return dispatch_troops();
        case GAME_COMMAND_SET_EMPIRE_SERVICE:
            return set_empire_service(arg0, arg1);
        case GAME_COMMAND_MARK_MESSAGE_READ:
            return mark_message_read(arg0);
        case GAME_COMMAND_DELETE_MESSAGE:
            return delete_message(arg0);
        case GAME_COMMAND_DELETE_MESSAGES:
            return delete_messages(arg0);
        case GAME_COMMAND_BUILD:
            return build(command->args);
        default:
            return 0;
    }
}

static void issue(const game_command *command)
{
    if (issue_handler) {
        issue_handler(command);
    } else {
        game_command_execute(command);
    }
}

void game_command_issue(game_command_type type, int arg0, int arg1)
{
    game_command command = { type, { arg0, arg1 } };
    issue(&command);
}

void game_command_issue_build(const building_construction_order *order)
{
    game_command command = { GAME_COMMAND_BUILD };
    command.args[GAME_COMMAND_BUILD_TYPE] = order->type;
    command.args[GAME_COMMAND_BUILD_START] = order->start_grid_offset;
    command.args[GAME_COMMAND_BUILD_END] = order->end_grid_offset;
    command.args[GAME_COMMAND_BUILD_ROTATION] = order->rotation.rotation;
    command.args[GAME_COMMAND_BUILD_VARIANT] = order->rotation.variant;
    command.args[GAME_COMMAND_BUILD_ROAD_ORIENTATION] = order->rotation.road_orientation;
    command.args[GAME_COMMAND_BUILD_CONFIRMED] = order->confirmed;
    issue(&command);
}

void game_command_set_handler(void (*handler)(const game_command *command))
{
    issue_handler = handler;
}
