#include "command.h"

#include "building/barracks.h"
#include "building/building.h"
#include "building/construction.h"
#include "building/count.h"
#include "building/data_transfer.h"
#include "building/distribution.h"
#include "building/dock.h"
#include "building/granary.h"
#include "building/house_population.h"
#include "building/menu.h"
#include "building/monument.h"
#include "building/properties.h"
#include "building/roadblock.h"
#include "building/storage.h"
#include "city/constants.h"
#include "city/culture.h"
#include "city/emperor.h"
#include "city/festival.h"
#include "city/finance.h"
#include "city/games.h"
#include "city/gods.h"
#include "city/houses.h"
#include "city/labor.h"
#include "city/message.h"
#include "city/migration.h"
#include "city/military.h"
#include "city/race_bet.h"
#include "city/ratings.h"
#include "city/request.h"
#include "city/resource.h"
#include "city/trade_policy.h"
#include "city/victory.h"
#include "city/view.h"
#include "city/warning.h"
#include "core/direction.h"
#include "empire/city.h"
#include "figure/figure.h"
#include "figure/formation.h"
#include "figure/formation_legion.h"
#include "figuretype/depot.h"
#include "game/campaign.h"
#include "game/cheats.h"
#include "game/orientation.h"
#include "game/resource.h"
#include "game/settings.h"
#include "game/shared_undo.h"
#include "game/speed.h"
#include "game/state.h"
#include "game/undo.h"
#include "graphics/window.h"
#include "map/grid.h"
#include "net/coop.h"
#include "scenario/property.h"
#include "scenario/request.h"
#include "sound/effect.h"
#include "widget/minimap.h"

#define LABOR_CATEGORIES 9
#define SALARY_RANKS 11
#define MAX_TAX_PERCENTAGE 25
#define MAX_WAGES 100
#define MAX_TRADE_THRESHOLD 100
#define MAX_BUILD_ROTATION 3
#define MAX_BUILD_VARIANT 63
#define MAX_DEPOT_THRESHOLD 32
#define MONUMENT_MODULE_COST 1000
#define DEPOT_THRESHOLD_STEP 4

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

static int set_empire_service(int order_id, int serving)
{
    int formation_id = formation_legion_from_order_id(order_id);
    if (!formation_id || !is_between(serving, 0, 1)) {
        return 0;
    }
    const formation *m = formation_get(formation_id);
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

// Returns the building if it exists and takes orders, which includes one just placed or mothballed
static building *ordered_building(int building_id)
{
    if (building_id <= 0 || building_id >= building_count()) {
        return 0;
    }
    building *b = building_get(building_id);
    if (b->state != BUILDING_STATE_IN_USE && b->state != BUILDING_STATE_CREATED &&
        b->state != BUILDING_STATE_MOTHBALLED) {
        return 0;
    }
    return b;
}

static int set_building_mothballed(int building_id, int mothballed)
{
    building *b = ordered_building(building_id);
    if (!b || !is_between(mothballed, 0, 1) || b->state == BUILDING_STATE_CREATED) {
        return 0;
    }
    if (building_monument_is_unfinished_monument(b)) {
        // halting construction keeps the workers
        if ((b->state == BUILDING_STATE_MOTHBALLED) != mothballed) {
            building_monument_toggle_construction_halted(b);
        }
    } else if (model_get_building(b->type)->laborers) {
        building_mothball_set(b, mothballed);
    } else {
        return 0;
    }
    return 1;
}

static building *storage_building(int building_id)
{
    building *b = ordered_building(building_id);
    if (!b || (b->type != BUILDING_WAREHOUSE && b->type != BUILDING_GRANARY) || !b->storage_id) {
        return 0;
    }
    return b;
}

static int set_storage_state(int building_id, int resource, int state)
{
    building *b = storage_building(building_id);
    if (!b || !is_storable_resource(resource) || !is_between(state, 0, BUILDING_STORAGE_STATE_MAX - 1)) {
        return 0;
    }
    building_storage_set_resource_state(b->storage_id, resource, state);
    return 1;
}

static int set_storage_all_states(int building_id, int accept)
{
    building *b = storage_building(building_id);
    if (!b || !is_between(accept, 0, 1)) {
        return 0;
    }
    if (accept) {
        building_storage_accept_all(b->storage_id);
    } else {
        building_storage_accept_none(b->storage_id);
    }
    return 1;
}

static int set_storage_quantity(int building_id, int resource, int quantity)
{
    building *b = storage_building(building_id);
    if (!b || !is_storable_resource(resource) || quantity % BUILDING_STORAGE_QUANTITY_4 ||
        !is_between(quantity, BUILDING_STORAGE_QUANTITY_4, BUILDING_STORAGE_QUANTITY_MAX)) {
        return 0;
    }
    building_storage_set_resource_quantity(b->storage_id, resource, quantity);
    return 1;
}

static int set_storage_permission(int building_id, int permission, int blocked)
{
    building *b = storage_building(building_id);
    if (!b || !is_between(permission, BUILDING_STORAGE_PERMISSION_MARKET, BUILDING_STORAGE_PERMISSION_CAESAR) ||
        !is_between(blocked, 0, 1)) {
        return 0;
    }
    building_storage_set_permission(permission, b, blocked);
    return 1;
}

static int set_storage_empty_all(int building_id, int empty_all)
{
    building *b = storage_building(building_id);
    if (!b || !is_between(empty_all, 0, 1)) {
        return 0;
    }
    if (building_storage_get_empty_all(building_id) != empty_all) {
        building_storage_toggle_empty_all(b->storage_id);
    }
    return 1;
}

static building *distributing_building(int building_id)
{
    building *b = ordered_building(building_id);
    if (!b || (!building_type_is_distributor(b->type) && !building_has_supplier_inventory(b->type))) {
        return 0;
    }
    return b;
}

static int set_distribution_good(int building_id, int resource, int accepted)
{
    building *b = distributing_building(building_id);
    if (!b || !is_between(resource, RESOURCE_MIN, RESOURCE_MAX - 1) || !is_between(accepted, 0, 1)) {
        return 0;
    }
    if ((b->accepted_goods[resource] != 0) != accepted) {
        building_distribution_toggle_good_accepted(b, resource);
    }
    return 1;
}

static int set_distribution_all(int building_id, int accepted)
{
    building *b = distributing_building(building_id);
    if (!b || !is_between(accepted, 0, 1)) {
        return 0;
    }
    if (accepted) {
        building_distribution_accept_all_goods(b);
    } else {
        building_distribution_unaccept_all_goods(b);
    }
    return 1;
}

static int set_building_stockpiling(int building_id, int stockpiling)
{
    building *b = ordered_building(building_id);
    if (!b || !building_is_primary_product_producer(b->type) || !is_between(stockpiling, 0, 1)) {
        return 0;
    }
    if (b->data.industry.is_stockpiling != stockpiling) {
        building_stockpiling_toggle(b);
    }
    return 1;
}

static building *roadblock(int building_id)
{
    building *b = ordered_building(building_id);
    return b && building_type_is_roadblock(b->type) ? b : 0;
}

static int set_roadblock_permission(int building_id, int permission, int allowed)
{
    building *b = roadblock(building_id);
    if (!b || !is_between(permission, PERMISSION_MAINTENANCE, PERMISSION_WATCHMAN) || !is_between(allowed, 0, 1)) {
        return 0;
    }
    if ((building_roadblock_get_permission(permission, b) != 0) != allowed) {
        building_roadblock_set_permission(permission, b);
    }
    return 1;
}

static int set_roadblock_all(int building_id, int allowed)
{
    building *b = roadblock(building_id);
    if (!b || !is_between(allowed, 0, 1)) {
        return 0;
    }
    if (allowed) {
        building_roadblock_accept_all(b);
    } else {
        building_roadblock_accept_none(b);
    }
    return 1;
}

static int set_dock_route(int dock_id, int route_id, int allowed)
{
    building *b = ordered_building(dock_id);
    // one bit per route
    if (!b || b->type != BUILDING_DOCK || !is_between(route_id, 0, 31) || !is_between(allowed, 0, 1)) {
        return 0;
    }
    building_dock_set_can_trade_with_route(route_id, dock_id, allowed);
    return 1;
}

static building *barracks(int building_id)
{
    building *b = ordered_building(building_id);
    return b && (b->type == BUILDING_BARRACKS || b->type == BUILDING_GRAND_TEMPLE_MARS) ? b : 0;
}

static int set_barracks_priority(int building_id, int priority)
{
    building *b = barracks(building_id);
    if (!b || !is_between(priority, PRIORITY_FORT, PRIORITY_WATCHTOWER)) {
        return 0;
    }
    building_barracks_set_priority(b, priority);
    return 1;
}

static int set_barracks_delivery(int building_id, int accepted)
{
    building *b = barracks(building_id);
    if (!b || !is_between(accepted, 0, 1)) {
        return 0;
    }
    if ((b->accepted_goods[RESOURCE_WEAPONS] != 0) != accepted) {
        building_barracks_toggle_delivery(b);
    }
    return 1;
}

// A legion that takes orders: one in the city that has not left for a distant battle
static formation *ordered_legion(int order_id)
{
    int formation_id = formation_legion_from_order_id(order_id);
    if (!formation_id) {
        return 0;
    }
    formation *m = formation_get(formation_id);
    return !m->in_distant_battle ? m : 0;
}

static int move_legion(int formation_id, int grid_offset)
{
    formation *m = ordered_legion(formation_id);
    if (!m || m->cursed_by_mars || grid_offset <= 0 || !map_grid_is_valid_offset(grid_offset)) {
        return 0;
    }
    map_tile tile = {
        .x = map_grid_offset_to_x(grid_offset),
        .y = map_grid_offset_to_y(grid_offset),
        .grid_offset = grid_offset
    };
    formation_legion_move_to(m, &tile);
    return 1;
}

static int return_legion_home(int formation_id)
{
    if (!formation_id) {
        formation_legion_return_home_all();
        return 1;
    }
    formation *m = ordered_legion(formation_id);
    if (!m) {
        return 0;
    }
    formation_legion_return_home(m);
    return 1;
}

static int return_legion_to_standard(int formation_id)
{
    if (!formation_id) {
        formation_legion_return_to_position_all();
        return 1;
    }
    formation *m = ordered_legion(formation_id);
    if (!m || !formation_legion_can_return_to_position(m)) {
        return 0;
    }
    formation_legion_return_to_position(m);
    return 1;
}

static int set_legion_layout(int formation_id, int layout)
{
    formation *m = ordered_legion(formation_id);
    if (!m) {
        return 0;
    }
    int is_infantry = m->figure_type == FIGURE_FORT_LEGIONARY || m->figure_type == FIGURE_FORT_INFANTRY;
    switch (layout) {
        case FORMATION_TORTOISE:
        case FORMATION_COLUMN:
            if (!is_infantry) {
                return 0;
            }
            break;
        case FORMATION_SINGLE_LINE_1:
        case FORMATION_SINGLE_LINE_2:
            if (is_infantry) {
                return 0;
            }
            break;
        case FORMATION_DOUBLE_LINE_1:
        case FORMATION_DOUBLE_LINE_2:
        case FORMATION_MOP_UP:
            break;
        default:
            return 0;
    }
    formation_legion_change_layout(m, layout);
    return 1;
}

// The map is shared, so it turns for everyone; each player keeps their own scroll and zoom
static int set_map_orientation(int orientation)
{
    if (city_view_is_own() || !is_between(orientation, DIR_0_TOP, DIR_6_LEFT) || orientation % 2 ||
        orientation == city_view_orientation()) {
        return 0;
    }
    if ((orientation - city_view_orientation() + DIR_8_NONE) % DIR_8_NONE == DIR_6_LEFT) {
        game_orientation_rotate_right();
    } else {
        while (city_view_orientation() != orientation) {
            game_orientation_rotate_left();
        }
    }
    window_invalidate();
    return 1;
}

static int paste_building_settings(const int32_t *args)
{
    building *b = ordered_building(args[0]);
    return b && building_data_transfer_apply_packed(b, &args[1]);
}

static building *depot(int building_id)
{
    building *b = ordered_building(building_id);
    return b && b->type == BUILDING_DEPOT ? b : 0;
}

static int set_depot_resource(int depot_id, int resource)
{
    building *b = depot(depot_id);
    if (!b || !is_storable_resource(resource)) {
        return 0;
    }
    b->data.depot.current_order.resource_type = resource;
    building_storage_check_depot_order(b);
    return 1;
}

// A warehouse or granary that takes the goods the depot moves, as the depot panel offers them
static int is_depot_storage(const building *depot, int building_id)
{
    building *store = storage_building(building_id);
    resource_type resource = depot->data.depot.current_order.resource_type;
    if (!resource) {
        resource = RESOURCE_MIN_FOOD;
    }
    return store && store->state != BUILDING_STATE_MOTHBALLED &&
        building_storage_resource_max_storable(store, resource) > 0;
}

static int set_depot_storage(int depot_id, int storage_id, int is_source)
{
    building *b = depot(depot_id);
    if (!b || (storage_id && !is_depot_storage(b, storage_id))) {
        return 0;
    }
    order *current = &b->data.depot.current_order;
    unsigned int *chosen = is_source ? &current->src_storage_id : &current->dst_storage_id;
    unsigned int *other = is_source ? &current->dst_storage_id : &current->src_storage_id;
    *chosen = storage_id;
    // one building cannot be both ends
    if (storage_id && *other == (unsigned int) storage_id) {
        *other = 0;
    }
    return 1;
}

static int set_depot_condition(int depot_id, int condition)
{
    building *b = depot(depot_id);
    if (!b || !is_between(condition, ORDER_CONDITION_NEVER, ORDER_CONDITION_DESTINATION_HAS_LESS_THAN)) {
        return 0;
    }
    b->data.depot.current_order.condition.condition_type = condition;
    return 1;
}

static int set_depot_threshold(int depot_id, int threshold)
{
    building *b = depot(depot_id);
    if (!b || !is_between(threshold, 0, MAX_DEPOT_THRESHOLD) || threshold % DEPOT_THRESHOLD_STEP) {
        return 0;
    }
    b->data.depot.current_order.condition.threshold = threshold;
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

static int player_of(const game_command *command)
{
    return command->from_guest != 0;
}

static int build(const game_command *command)
{
    const int32_t *args = command->args;
    int type = args[GAME_COMMAND_BUILD_TYPE];
    // the road orientation also carries which side the player looked from, if each looks from their own
    int road_orientation = args[GAME_COMMAND_BUILD_ROAD_ORIENTATION] % 256;
    int view = args[GAME_COMMAND_BUILD_ROAD_ORIENTATION] / 256 * 2;
    if (!is_between(args[GAME_COMMAND_BUILD_ROAD_ORIENTATION], 0, GAME_COMMAND_PAIR(3, 255))) {
        return 0;
    }
    if (!is_between(type, BUILDING_NONE + 1, BUILDING_TYPE_MAX - 1) || !building_menu_is_enabled(type) ||
        !is_build_tile(args[GAME_COMMAND_BUILD_START], type) ||
        !is_build_tile(args[GAME_COMMAND_BUILD_END], type) ||
        !is_between(args[GAME_COMMAND_BUILD_ROTATION], 0, MAX_BUILD_ROTATION) ||
        !is_between(args[GAME_COMMAND_BUILD_VARIANT], 0, MAX_BUILD_VARIANT) ||
        !is_between(road_orientation, 1, 2) ||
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
            .road_orientation = road_orientation
        },
        .confirmed = args[GAME_COMMAND_BUILD_CONFIRMED]
    };
    if (city_view_is_own()) {
        city_view_set_placement_orientation(view);
    }
    int built = building_construction_execute(&order, player_of(command));
    city_view_set_placement_orientation(-1);
    if (!built) {
        return 0;
    }
    widget_minimap_invalidate();
    return 1;
}

static int accept_victory(void)
{
    if (!city_victory_awaits_decision()) {
        return 0;
    }
    game_campaign_promote_governor(scenario_campaign_mission());
    city_victory_accept();
    return 1;
}

static int continue_governing(int months)
{
    // the first two ranks of the original campaign do not offer it
    if (!city_victory_awaits_decision() || (months != 24 && months != 60) ||
        (game_campaign_is_original() && scenario_campaign_rank() < 2)) {
        return 0;
    }
    game_campaign_promote_governor(scenario_campaign_mission());
    city_victory_continue_governing(months);
    city_victory_reset();
    return 1;
}

static int set_paused(int paused)
{
    if (paused != 0 && paused != 1) {
        return 0;
    }
    if (paused) {
        game_state_pause();
    } else {
        game_state_unpause();
    }
    return 1;
}

static int set_speed(int speed)
{
    if (speed != game_speed_get_speed(game_speed_get_index(speed))) {
        return 0;
    }
    return setting_set_game_speed(speed);
}

static int set_city_mint_output(int building_id, int resource)
{
    building *b = ordered_building(building_id);
    if (!b || b->type != BUILDING_CITY_MINT || (resource != RESOURCE_DENARII && resource != RESOURCE_GOLD) ||
        b->output_resource_id == resource) {
        return 0;
    }
    b->output_resource_id = resource;
    b->data.industry.progress = 0;
    b->data.industry.age_months = 0;
    b->data.industry.average_production_per_month = 0;
    b->data.industry.production_current_month = 0;
    return 1;
}

static int add_monument_module(int building_id, int module)
{
    building *b = ordered_building(building_id);
    if (!b || (!building_monument_is_grand_temple(b->type) && b->type != BUILDING_PANTHEON) ||
        !is_between(module, 1, 2) || !building_monument_add_module(b, module)) {
        return 0;
    }
    // charged only once, even if both players chose a module
    city_finance_process_construction(MONUMENT_MODULE_COST);
    return 1;
}

static int recall_depot_cart(int figure_id)
{
    if (figure_id <= 0 || figure_id >= (int) figure_count()) {
        return 0;
    }
    figure *f = figure_get(figure_id);
    if (f->type != FIGURE_DEPOT_CART_PUSHER || f->state != FIGURE_STATE_ALIVE) {
        return 0;
    }
    figure_depot_recall(f);
    return 1;
}

static int hold_games(int games_id)
{
    if (!is_between(games_id, 1, MAX_GAMES) || city_festival_games_active() ||
        city_festival_games_planning_time() || city_festival_games_cooldown() || !city_games_can_hold(games_id)) {
        return 0;
    }
    city_games_select(games_id);
    city_games_schedule(games_id);
    return 1;
}

static int place_race_bet(int horse, int amount)
{
    if (!is_between(horse, BLUE_HORSE, GREEN_HORSE) || !is_between(amount, 1, city_emperor_personal_savings())) {
        return 0;
    }
    if (!city_games_place_bet(horse, amount)) {
        city_warning_show(WARNING_RACE_BET_ALREADY_PLACED, NEW_WARNING_SLOT);
        return 0;
    }
    return 1;
}

static int undo(const game_command *command)
{
    if (!game_shared_undo_perform(player_of(command))) {
        city_warning_show(WARNING_COOP_UNDO_REFUSED, NEW_WARNING_SLOT);
        return 0;
    }
    widget_minimap_invalidate();
    return 1;
}

int game_command_is_host_only(game_command_type type)
{
    return type == GAME_COMMAND_ACCEPT_VICTORY || type == GAME_COMMAND_CONTINUE_GOVERNING ||
        type == GAME_COMMAND_CHEAT;
}

static int execute(const game_command *command)
{
    int arg0 = command->args[0];
    int arg1 = command->args[1];
    // for commands that take a pair as their second argument; a negative one is refused
    int first = arg1 < 0 ? -1 : arg1 / 256;
    int second = arg1 < 0 ? -1 : arg1 % 256;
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
        case GAME_COMMAND_SET_BUILDING_MOTHBALLED:
            return set_building_mothballed(arg0, arg1);
        case GAME_COMMAND_SET_STORAGE_STATE:
            return set_storage_state(arg0, first, second);
        case GAME_COMMAND_SET_STORAGE_ALL_STATES:
            return set_storage_all_states(arg0, arg1);
        case GAME_COMMAND_SET_STORAGE_QUANTITY:
            return set_storage_quantity(arg0, first, second);
        case GAME_COMMAND_SET_STORAGE_PERMISSION:
            return set_storage_permission(arg0, first, second);
        case GAME_COMMAND_SET_STORAGE_EMPTY_ALL:
            return set_storage_empty_all(arg0, arg1);
        case GAME_COMMAND_SET_DISTRIBUTION_GOOD:
            return set_distribution_good(arg0, first, second);
        case GAME_COMMAND_SET_DISTRIBUTION_ALL:
            return set_distribution_all(arg0, arg1);
        case GAME_COMMAND_SET_BUILDING_STOCKPILING:
            return set_building_stockpiling(arg0, arg1);
        case GAME_COMMAND_SET_ROADBLOCK_PERMISSION:
            return set_roadblock_permission(arg0, first, second);
        case GAME_COMMAND_SET_ROADBLOCK_ALL:
            return set_roadblock_all(arg0, arg1);
        case GAME_COMMAND_SET_DOCK_ROUTE:
            return set_dock_route(arg0, first, second);
        case GAME_COMMAND_SET_BARRACKS_PRIORITY:
            return set_barracks_priority(arg0, arg1);
        case GAME_COMMAND_SET_BARRACKS_DELIVERY:
            return set_barracks_delivery(arg0, arg1);
        case GAME_COMMAND_MOVE_LEGION:
            return move_legion(arg0, arg1);
        case GAME_COMMAND_RETURN_LEGION_HOME:
            return return_legion_home(arg0);
        case GAME_COMMAND_RETURN_LEGION_TO_STANDARD:
            return return_legion_to_standard(arg0);
        case GAME_COMMAND_SET_LEGION_LAYOUT:
            return set_legion_layout(arg0, arg1);
        case GAME_COMMAND_BUILD:
            return build(command);
        case GAME_COMMAND_SET_MAP_ORIENTATION:
            return set_map_orientation(arg0);
        case GAME_COMMAND_PASTE_BUILDING_SETTINGS:
            return paste_building_settings(command->args);
        case GAME_COMMAND_SET_DEPOT_RESOURCE:
            return set_depot_resource(arg0, arg1);
        case GAME_COMMAND_SET_DEPOT_SOURCE:
            return set_depot_storage(arg0, arg1, 1);
        case GAME_COMMAND_SET_DEPOT_DESTINATION:
            return set_depot_storage(arg0, arg1, 0);
        case GAME_COMMAND_SET_DEPOT_CONDITION:
            return set_depot_condition(arg0, arg1);
        case GAME_COMMAND_SET_DEPOT_THRESHOLD:
            return set_depot_threshold(arg0, arg1);
        case GAME_COMMAND_ACCEPT_VICTORY:
            return accept_victory();
        case GAME_COMMAND_CONTINUE_GOVERNING:
            return continue_governing(arg0);
        case GAME_COMMAND_SET_PAUSED:
            return set_paused(arg0);
        case GAME_COMMAND_SET_SPEED:
            return set_speed(arg0);
        case GAME_COMMAND_CHEAT: {
            int values[GAME_CHEAT_VALUES];
            for (int i = 0; i < GAME_CHEAT_VALUES; i++) {
                values[i] = command->args[1 + i];
            }
            unsigned int undo_disabled = game_undo_times_disabled();
            int done = game_cheat_execute(arg0, values, game_command_is_passed_on());
            // as in a tick: a cheat that ends a lone player's undo, by destroying a building, ends everybody's
            if (game_undo_times_disabled() != undo_disabled) {
                game_shared_undo_clear();
            }
            return done;
        }
        case GAME_COMMAND_SET_CITY_MINT_OUTPUT:
            return set_city_mint_output(arg0, arg1);
        case GAME_COMMAND_ADD_MONUMENT_MODULE:
            return add_monument_module(arg0, arg1);
        case GAME_COMMAND_RECALL_DEPOT_CART:
            return recall_depot_cart(arg0);
        case GAME_COMMAND_HOLD_GAMES:
            return hold_games(arg0);
        case GAME_COMMAND_PLACE_RACE_BET:
            return place_race_bet(arg0, arg1);
        case GAME_COMMAND_UNDO:
            return undo(command);
        default:
            return 0;
    }
}

static int apply(const game_command *command)
{
    int applied = execute(command);
    if (applied) {
        // an open window may show what changed, and in co-op the change arrives after it was drawn
        window_request_refresh();
    }
    return applied;
}

int game_command_execute(const game_command *command)
{
    int applied = apply(command);
    // in a shared city, heard once the city has taken the order; alone, the city view plays it
    if (applied && command->type == GAME_COMMAND_BUILD && building_construction_is_shared()) {
        sound_effect_play(SOUND_EFFECT_BUILD);
    }
    return applied;
}

int game_command_execute_for_other(const game_command *command)
{
    city_warning_set_muted(1);
    int applied = apply(command);
    city_warning_set_muted(0);
    return applied;
}

static void issue(const game_command *command)
{
    if (issue_handler) {
        issue_handler(command);
    } else {
        game_command_execute(command);
    }
}

static int is_legion_order(game_command_type type)
{
    return type == GAME_COMMAND_MOVE_LEGION || type == GAME_COMMAND_RETURN_LEGION_HOME ||
        type == GAME_COMMAND_RETURN_LEGION_TO_STANDARD || type == GAME_COMMAND_SET_LEGION_LAYOUT ||
        type == GAME_COMMAND_SET_EMPIRE_SERVICE;
}

void game_command_issue(game_command_type type, int arg0, int arg1)
{
    // The order is for the legion that has this number now, not for one that takes the number before
    // the order is carried out. 0 stays 0: all legions.
    if (arg0 && is_legion_order(type)) {
        arg0 = formation_legion_order_id(arg0);
    }
    game_command command = { type, { arg0, arg1 } };
    issue(&command);
}

int game_command_can_undo(void)
{
    return building_construction_is_shared() ?
        game_shared_undo_is_available(coop_is_guest()) : game_can_undo();
}

void game_command_issue_undo(void)
{
    if (!building_construction_is_shared()) {
        game_undo_perform();
        window_invalidate();
    } else if (game_command_can_undo()) {
        game_command_issue(GAME_COMMAND_UNDO, 0, 0);
    }
}

void game_command_issue_toggle_pause(void)
{
    game_command_issue(GAME_COMMAND_SET_PAUSED, !game_state_is_paused(), 0);
}

void game_command_issue_speed_step(int faster)
{
    int index = game_speed_get_index(setting_game_speed()) + (faster ? 1 : -1);
    if (index >= 0 && index < TOTAL_GAME_SPEEDS) {
        game_command_issue(GAME_COMMAND_SET_SPEED, game_speed_get_speed(index), 0);
    }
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
    if (city_view_is_own()) {
        command.args[GAME_COMMAND_BUILD_ROAD_ORIENTATION] =
            GAME_COMMAND_PAIR(city_view_orientation() / 2, order->rotation.road_orientation);
    }
    command.args[GAME_COMMAND_BUILD_CONFIRMED] = order->confirmed;
    issue(&command);
}

void game_command_issue_paste(int building_id)
{
    if (!building_data_transfer_possible(building_get(building_id), 0)) {
        return;
    }
    game_command command = { GAME_COMMAND_PASTE_BUILDING_SETTINGS, { building_id } };
    building_data_transfer_pack(&command.args[1]);
    issue(&command);
    city_warning_show(WARNING_DATA_PASTE_SUCCESS, NEW_WARNING_SLOT);
}

void game_command_issue_cheat(int cheat, const int *values)
{
    game_command command = { GAME_COMMAND_CHEAT, { cheat } };
    if (values) {
        for (int i = 0; i < GAME_CHEAT_VALUES; i++) {
            command.args[1 + i] = values[i];
        }
    }
    issue(&command);
}

int game_command_is_passed_on(void)
{
    return issue_handler != 0;
}

void game_command_set_handler(void (*handler)(const game_command *command))
{
    issue_handler = handler;
}
