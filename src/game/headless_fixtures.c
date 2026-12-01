#include "headless_fixtures.h"

#include "building/building.h"
#include "building/construction_building.h"
#include "building/data_transfer.h"
#include "building/image.h"
#include "building/monument.h"
#include "building/properties.h"
#include "building/storage.h"
#include "building/warehouse.h"
#include "city/constants.h"
#include "city/emperor.h"
#include "city/festival.h"
#include "city/finance.h"
#include "city/games.h"
#include "city/military.h"
#include "city/race_bet.h"
#include "city/resource.h"
#include "city/trade_policy.h"
#include "city/victory.h"
#include "city/view.h"
#include "core/direction.h"
#include "figure/action.h"
#include "figure/figure.h"
#include "figure/formation.h"
#include "figure/formation_legion.h"
#include "game/campaign.h"
#include "game/cheats.h"
#include "game/command.h"
#include "game/headless_fixtures_files.h"
#include "game/resource.h"
#include "game/tick.h"
#include "game/time.h"
#include "map/building_tiles.h"
#include "map/grid.h"
#include "map/terrain.h"
#include "map/tiles.h"
#include "net/coop.h"
#include "scenario/data.h"
#include "scenario/distant_battle.h"
#include "scenario/property.h"
#include "scenario/request.h"
#include "scenario/types.h"
#include "window/city.h"

#include <stdio.h>
#include <string.h>

#define REQUESTED_MONEY 100
#define REQUESTED_LOADS 2
#define SOLDIERS 8
#define TRAVEL_MONTHS 4
// enough to empty every warehouse of one resource
#define ALL_LOADS 10000
#define WAREHOUSE_SIZE 3
#define FORT_GROUND_SIZE 4
#define TEMPLE_MODULE_COST 1000
#define GAMES_SAVINGS 100000
#define IMPERIAL_GAMES 2

static struct {
    int print;
    int failed;
} data;

static void expect(const char *what, game_command_type type, int arg0, int arg1, int applies)
{
    game_command command = { type, { arg0, arg1 } };
    int applied = game_command_execute(&command);
    if (data.print) {
        printf("FIXTURE %s: %s\n", what, applied ? "applied" : "refused");
    }
    if (applied != applies) {
        fprintf(stderr, "headless: fixture '%s' should have been %s\n", what, applies ? "applied" : "refused");
        data.failed = 1;
    }
}

static void require(const char *what, int condition)
{
    if (!condition) {
        fprintf(stderr, "headless: fixture failed: %s\n", what);
        data.failed = 1;
    }
}

// Trees are in the way of many cities, and the new building may as well cover them
#define IN_THE_WAY (TERRAIN_NOT_CLEAR & ~(TERRAIN_TREE | TERRAIN_SHRUB))

// A fort also needs room for its parade ground, east of it and one tile further north
static int find_clear_area(int size, int with_fort_ground, int in_the_way, int *x_found, int *y_found)
{
    int width, height;
    map_grid_size(&width, &height);
    for (int y = 1; y < height - size - FORT_GROUND_SIZE; y++) {
        for (int x = 1; x < width - size - FORT_GROUND_SIZE; x++) {
            if (map_tiles_are_clear(x, y, size, in_the_way, 1) && (!with_fort_ground ||
                map_tiles_are_clear(x + size, y - 1, FORT_GROUND_SIZE, in_the_way, 1))) {
                *x_found = x;
                *y_found = y;
                return 1;
            }
        }
    }
    return 0;
}

static building *place_building(building_type type, int x, int y)
{
    building *b = building_create(type, x, y);
    b->state = BUILDING_STATE_IN_USE;
    map_building_tiles_add(b->id, x, y, b->size, building_image_get(b), TERRAIN_BUILDING);
    return b;
}

static void add_working_monument(building_type type)
{
    building *b = building_first_of_type(type);
    if (!b) {
        int x, y;
        if (!find_clear_area(building_properties_for_type(type)->size, 0, IN_THE_WAY, &x, &y)) {
            require("no room for a monument", 0);
            return;
        }
        b = place_building(type, x, y);
    }
    b->state = BUILDING_STATE_IN_USE;
    b->monument.phase = MONUMENT_FINISHED;
    b->num_workers = model_get_building(type)->laborers;
    require("monument does not work", building_monument_working(type));
}

static void set_up_trade_policy(const char *name, trade_policy_type type, building_type monument)
{
    trade_policy policy = city_trade_policy_get(type) == TRADE_POLICY_1 ? TRADE_POLICY_2 : TRADE_POLICY_1;
    char text[64];
    if (!building_monument_working(monument)) {
        snprintf(text, sizeof(text), "%s trade policy without its monument", name);
        expect(text, GAME_COMMAND_SET_TRADE_POLICY, type, policy, 0);
        add_working_monument(monument);
    }
    int treasury = city_finance_treasury();
    snprintf(text, sizeof(text), "%s trade policy", name);
    expect(text, GAME_COMMAND_SET_TRADE_POLICY, type, policy, 1);
    require("trade policy not set", city_trade_policy_get(type) == policy);
    require("trade policy not paid", city_finance_treasury() < treasury);
    snprintf(text, sizeof(text), "%s trade policy already in force", name);
    expect(text, GAME_COMMAND_SET_TRADE_POLICY, type, policy, 0);
}

static int force_request(resource_type resource, int amount)
{
    int id = scenario_request_new();
    if (id < 0) {
        return -1;
    }
    scenario_request request = *scenario_request_get(id);
    request.resource = resource;
    request.amount.min = amount;
    request.amount.max = amount;
    request.deadline_years = 2;
    request.state = REQUEST_STATE_NORMAL;
    request.visible = 0;
    request.repeat.times = 0;
    scenario_request_update(&request);
    return scenario_request_force_start(id) ? id : -1;
}

static void set_up_money_request(void)
{
    if (city_finance_treasury() <= REQUESTED_MONEY) {
        city_finance_process_sundry(-10 * REQUESTED_MONEY);
    }
    int id = force_request(RESOURCE_DENARII, REQUESTED_MONEY);
    require("no money request", id >= 0);
    int treasury = city_finance_treasury();
    expect("money request", GAME_COMMAND_DISPATCH_REQUEST, id, 0, 1);
    require("money not sent", city_finance_treasury() == treasury - REQUESTED_MONEY);
    expect("money request sent twice", GAME_COMMAND_DISPATCH_REQUEST, id, 0, 0);
}

static void add_warehouse(void)
{
    int x, y;
    if (!find_clear_area(WAREHOUSE_SIZE, 0, TERRAIN_NOT_CLEAR, &x, &y)) {
        require("no room for a warehouse", 0);
        return;
    }
    require("warehouse not built", building_construction_place_building(BUILDING_WAREHOUSE, x, y, 1));
    // a new building is only in use from the next tick
    building *b = building_first_of_type(BUILDING_WAREHOUSE);
    for (; b; b = b->next_part_building_id ? building_get(b->next_part_building_id) : 0) {
        b->state = BUILDING_STATE_IN_USE;
    }
}

// Warehouses may be full, in which case other goods make way
static int store_goods(resource_type resource, int loads)
{
    if (!building_first_of_type(BUILDING_WAREHOUSE)) {
        add_warehouse();
    }
    loads = building_warehouses_add_resource(resource, loads, 0);
    for (resource_type other = RESOURCE_MIN; other < RESOURCE_MAX && loads; other++) {
        if (other != resource) {
            building_warehouses_remove_resource(other, ALL_LOADS);
            loads = building_warehouses_add_resource(resource, loads, 0);
        }
    }
    return !loads;
}

static void set_up_goods_request(resource_type resource)
{
    // ask for more than the city has, so that the request is first out of reach
    int stored = city_resource_get_amount_for_request(resource, 1);
    int amount = stored + REQUESTED_LOADS;
    int id = force_request(resource, amount);
    require("no goods request", id >= 0);
    expect("goods request without the goods", GAME_COMMAND_DISPATCH_REQUEST, id, 0, 0);
    require("no warehouse room for the goods", store_goods(resource, REQUESTED_LOADS));
    stored = city_resource_get_amount_for_request(resource, amount);
    expect("goods request", GAME_COMMAND_DISPATCH_REQUEST, id, 0, 1);
    require("goods not sent", city_resource_get_amount_for_request(resource, amount) < stored);
    expect("goods request sent twice", GAME_COMMAND_DISPATCH_REQUEST, id, 0, 0);
}

static int first_legion_at_home(void)
{
    for (int i = 1; i < formation_count(); i++) {
        const formation *m = formation_get(i);
        if (m->in_use && m->is_legion && m->num_figures > 0 && !m->in_distant_battle) {
            return i;
        }
    }
    return 0;
}

static void add_legion(void)
{
    int x, y;
    int size = building_properties_for_type(BUILDING_FORT_LEGIONARIES)->size;
    if (!find_clear_area(size, 1, IN_THE_WAY, &x, &y)) {
        require("no room for a fort", 0);
        return;
    }
    building *fort = place_building(BUILDING_FORT_LEGIONARIES, x, y);
    fort->subtype.fort_figure_type = FIGURE_FORT_LEGIONARY;
    int fort_id = fort->id;
    building *ground = place_building(BUILDING_FORT_GROUND, x + size, y - 1);
    fort = building_get(fort_id);
    fort->next_part_building_id = ground->id;
    ground->prev_part_building_id = fort_id;
    fort->formation_id = formation_legion_create_for_fort(fort);
    ground->formation_id = fort->formation_id;
    for (int i = 0; i < SOLDIERS; i++) {
        figure *f = figure_create(FIGURE_FORT_LEGIONARY, ground->x, ground->y, DIR_0_TOP);
        f->formation_id = fort->formation_id;
        f->formation_at_rest = 1;
        f->action_state = FIGURE_ACTION_81_SOLDIER_GOING_TO_FORT;
    }
    formation_calculate_figures();
}

static void set_up_distant_battle(void)
{
    for (int i = 1; i < formation_count(); i++) {
        const formation *m = formation_get(i);
        if (m->in_use && m->is_legion && m->empire_service) {
            expect("legion leaves empire service", GAME_COMMAND_SET_EMPIRE_SERVICE, i, 0, 1);
        }
    }
    expect("troops without a battle or legions", GAME_COMMAND_DISPATCH_TROOPS, 0, 0, 0);
    // scenarios without a distant battle on their empire map have no travel time
    if (scenario_distant_battle_roman_travel_months() <= 0) {
        scenario.empire.distant_battle_roman_travel_months = TRAVEL_MONTHS;
        scenario.empire.distant_battle_enemy_travel_months = TRAVEL_MONTHS;
    }
    city_military_init_distant_battle(10);
    if (!first_legion_at_home()) {
        add_legion();
    }
    int legion = first_legion_at_home();
    require("no legion", legion);
    expect("troops with no legion on empire service", GAME_COMMAND_DISPATCH_TROOPS, 0, 0, 0);
    expect("legion on empire service", GAME_COMMAND_SET_EMPIRE_SERVICE, legion, 1, 1);
    expect("troops", GAME_COMMAND_DISPATCH_TROOPS, 0, 0, 1);
    require("troops not on their way", city_military_distant_battle_roman_army_is_traveling_forth());
    require("legion still at home", legion && formation_get(legion)->in_distant_battle);
    expect("troops sent twice", GAME_COMMAND_DISPATCH_TROOPS, 0, 0, 0);
}

// The orders are left as they were found, apart from the last ones, which the run keeps
static void set_up_storage_orders(void)
{
    const building *b = building_first_of_type(BUILDING_WAREHOUSE);
    require("no warehouse for storage orders", b != 0);
    if (!b) {
        return;
    }
    int id = b->id;
    const building_storage *storage = building_storage_get(b->storage_id);
    const resource_storage_entry *pottery = &storage->resource_state[RESOURCE_POTTERY];

    expect("orders for no building", GAME_COMMAND_SET_STORAGE_ALL_STATES, 0, 0, 0);
    expect("orders for a missing building", GAME_COMMAND_SET_STORAGE_ALL_STATES, building_count(), 0, 0);
    expect("unknown storage state", GAME_COMMAND_SET_STORAGE_STATE, id,
        GAME_COMMAND_PAIR(RESOURCE_POTTERY, BUILDING_STORAGE_STATE_MAX), 0);
    expect("negative storage order", GAME_COMMAND_SET_STORAGE_STATE, id, -1, 0);
    expect("uneven storage quantity", GAME_COMMAND_SET_STORAGE_QUANTITY, id,
        GAME_COMMAND_PAIR(RESOURCE_POTTERY, 5), 0);
    expect("unknown storage permission", GAME_COMMAND_SET_STORAGE_PERMISSION, id,
        GAME_COMMAND_PAIR(BUILDING_STORAGE_PERMISSION_CAESAR + 1, 1), 0);
    expect("unknown empty order", GAME_COMMAND_SET_STORAGE_EMPTY_ALL, id, 2, 0);
    expect("goods for a warehouse that distributes none", GAME_COMMAND_SET_DISTRIBUTION_ALL, id, 0, 0);

    expect("accept nothing", GAME_COMMAND_SET_STORAGE_ALL_STATES, id, 0, 1);
    require("warehouse still accepts goods", building_storage_check_if_accepts_nothing(b->storage_id));
    expect("get pottery", GAME_COMMAND_SET_STORAGE_STATE, id,
        GAME_COMMAND_PAIR(RESOURCE_POTTERY, BUILDING_STORAGE_STATE_GETTING), 1);
    expect("pottery quantity", GAME_COMMAND_SET_STORAGE_QUANTITY, id,
        GAME_COMMAND_PAIR(RESOURCE_POTTERY, BUILDING_STORAGE_QUANTITY_16), 1);
    require("pottery order not stored", pottery->state == BUILDING_STORAGE_STATE_GETTING &&
        pottery->quantity == BUILDING_STORAGE_QUANTITY_16);
    expect("block traders", GAME_COMMAND_SET_STORAGE_PERMISSION, id,
        GAME_COMMAND_PAIR(BUILDING_STORAGE_PERMISSION_TRADERS, 1), 1);
    require("traders not blocked", !building_storage_get_permission(BUILDING_STORAGE_PERMISSION_TRADERS,
        building_get(id)));
    expect("empty the warehouse", GAME_COMMAND_SET_STORAGE_EMPTY_ALL, id, 1, 1);
    expect("empty the warehouse again", GAME_COMMAND_SET_STORAGE_EMPTY_ALL, id, 1, 1);
    require("warehouse not emptying", building_storage_get_empty_all(id));
    expect("stop emptying", GAME_COMMAND_SET_STORAGE_EMPTY_ALL, id, 0, 1);

    expect("mothball nothing", GAME_COMMAND_SET_BUILDING_MOTHBALLED, 0, 1, 0);
    expect("unknown mothball order", GAME_COMMAND_SET_BUILDING_MOTHBALLED, id, 2, 0);
    expect("mothball", GAME_COMMAND_SET_BUILDING_MOTHBALLED, id, 1, 1);
    expect("mothball again", GAME_COMMAND_SET_BUILDING_MOTHBALLED, id, 1, 1);
    require("warehouse not mothballed", building_get(id)->state == BUILDING_STATE_MOTHBALLED);
    expect("reopen", GAME_COMMAND_SET_BUILDING_MOTHBALLED, id, 0, 1);
    require("warehouse not reopened", building_get(id)->state == BUILDING_STATE_IN_USE);
}

// Distributors take goods orders; the check is skipped in a city without a market
static void set_up_distribution_orders(void)
{
    const building *b = building_first_of_type(BUILDING_MARKET);
    if (!b) {
        return;
    }
    int id = b->id;
    expect("storage order for a market", GAME_COMMAND_SET_STORAGE_ALL_STATES, id, 1, 0);
    expect("unknown good", GAME_COMMAND_SET_DISTRIBUTION_GOOD, id, GAME_COMMAND_PAIR(RESOURCE_MAX, 1), 0);
    expect("market takes nothing", GAME_COMMAND_SET_DISTRIBUTION_ALL, id, 0, 1);
    expect("market takes pottery", GAME_COMMAND_SET_DISTRIBUTION_GOOD, id,
        GAME_COMMAND_PAIR(RESOURCE_POTTERY, 1), 1);
    require("market orders not stored", building_get(id)->accepted_goods[RESOURCE_POTTERY] &&
        !building_get(id)->accepted_goods[RESOURCE_WHEAT]);
}

// Settings that only some buildings take are refused for a warehouse
static void check_refused_orders(void)
{
    const building *b = building_first_of_type(BUILDING_WAREHOUSE);
    int id = b ? b->id : 0;
    expect("stockpiling a warehouse", GAME_COMMAND_SET_BUILDING_STOCKPILING, id, 1, 0);
    expect("roadblock order for no building", GAME_COMMAND_SET_ROADBLOCK_ALL, 0, 1, 0);
    expect("dock route for a warehouse", GAME_COMMAND_SET_DOCK_ROUTE, id, GAME_COMMAND_PAIR(1, 1), 0);
    expect("barracks order for a warehouse", GAME_COMMAND_SET_BARRACKS_PRIORITY, id, 0, 0);
    expect("barracks delivery for a warehouse", GAME_COMMAND_SET_BARRACKS_DELIVERY, id, 0, 0);
}

static int last_legion(void)
{
    for (int i = formation_count() - 1; i > 0; i--) {
        const formation *m = formation_get(i);
        if (m->in_use && m->is_legion) {
            return i;
        }
    }
    return 0;
}

static void remove_fort_of(int legion)
{
    building *fort = building_get(formation_get(legion)->building_id);
    building *ground = building_get(fort->next_part_building_id);
    map_building_tiles_remove(ground->id, ground->x, ground->y);
    map_building_tiles_remove(fort->id, fort->x, fort->y);
    building_delete(ground);
    building_delete(fort);
}

// An order for a disbanded legion must not reach a new one that takes its number
static void check_orders_for_gone_legion(void)
{
    add_legion();
    int legion = last_legion();
    int order = formation_legion_order_id(legion);
    expect("order naming a legion", GAME_COMMAND_RETURN_LEGION_HOME, order, 0, 1);
    remove_fort_of(legion);
    expect("order for a disbanded legion", GAME_COMMAND_RETURN_LEGION_HOME, order, 0, 0);
    add_legion();
    require("legion number not taken again", last_legion() == legion);
    expect("layout for the disbanded legion", GAME_COMMAND_SET_LEGION_LAYOUT, order, FORMATION_DOUBLE_LINE_1, 0);
    expect("empire service for the disbanded legion", GAME_COMMAND_SET_EMPIRE_SERVICE, order, 1, 0);
    expect("order for its successor", GAME_COMMAND_RETURN_LEGION_HOME, formation_legion_order_id(legion), 0, 1);
    remove_fort_of(legion);
}

static void set_up_legion_orders(void)
{
    if (!first_legion_at_home()) {
        add_legion();
    }
    int legion = first_legion_at_home();
    require("no legion for orders", legion);
    expect("move no legion", GAME_COMMAND_MOVE_LEGION, 0, 1, 0);
    expect("move off the map", GAME_COMMAND_MOVE_LEGION, legion, -1, 0);
    expect("orders for a missing legion", GAME_COMMAND_RETURN_LEGION_HOME, formation_count(), 0, 0);
    expect("unknown layout", GAME_COMMAND_SET_LEGION_LAYOUT, legion, -1, 0);
    expect("legion layout", GAME_COMMAND_SET_LEGION_LAYOUT, legion, FORMATION_DOUBLE_LINE_1, 1);
    require("layout not changed", formation_get(legion)->layout == FORMATION_DOUBLE_LINE_1);
    expect("legion home", GAME_COMMAND_RETURN_LEGION_HOME, legion, 0, 1);
    expect("every legion home", GAME_COMMAND_RETURN_LEGION_HOME, 0, 0, 1);
    expect("every legion to its standard", GAME_COMMAND_RETURN_LEGION_TO_STANDARD, 0, 0, 1);
    check_orders_for_gone_legion();
}

static void expect_paste(const char *what, int building_id, int applies)
{
    game_command command = { GAME_COMMAND_PASTE_BUILDING_SETTINGS, { building_id } };
    building_data_transfer_pack(&command.args[1]);
    int applied = game_command_execute(&command);
    if (data.print) {
        printf("FIXTURE %s: %s\n", what, applied ? "applied" : "refused");
    }
    if (applied != applies) {
        fprintf(stderr, "headless: fixture '%s' should have been %s\n", what, applies ? "applied" : "refused");
        data.failed = 1;
    }
}

static int add_depot(void)
{
    int x, y;
    if (!find_clear_area(building_properties_for_type(BUILDING_DEPOT)->size, 0, IN_THE_WAY, &x, &y)) {
        return 0;
    }
    return place_building(BUILDING_DEPOT, x, y)->id;
}

// Runs after the storage orders, which leave a warehouse that gets pottery
static void set_up_depot_orders(void)
{
    const building *b = building_first_of_type(BUILDING_WAREHOUSE);
    int warehouse = b ? b->id : 0;
    int id = add_depot();
    require("no depot for orders", id && warehouse);
    if (!id || !warehouse) {
        return;
    }
    const order *current = &building_get(id)->data.depot.current_order;

    expect("depot order for a warehouse", GAME_COMMAND_SET_DEPOT_RESOURCE, warehouse, RESOURCE_POTTERY, 0);
    expect("depot moving nothing", GAME_COMMAND_SET_DEPOT_RESOURCE, id, RESOURCE_NONE, 0);
    expect("depot moving pottery", GAME_COMMAND_SET_DEPOT_RESOURCE, id, RESOURCE_POTTERY, 1);
    expect("depot as its own source", GAME_COMMAND_SET_DEPOT_SOURCE, id, id, 0);
    expect("missing source", GAME_COMMAND_SET_DEPOT_SOURCE, id, building_count(), 0);
    expect("depot source", GAME_COMMAND_SET_DEPOT_SOURCE, id, warehouse, 1);
    require("source not stored", current->src_storage_id == (unsigned int) warehouse);
    expect("depot destination", GAME_COMMAND_SET_DEPOT_DESTINATION, id, warehouse, 1);
    require("both ends at one building", !current->src_storage_id &&
        current->dst_storage_id == (unsigned int) warehouse);
    expect("unknown condition", GAME_COMMAND_SET_DEPOT_CONDITION, id,
        ORDER_CONDITION_DESTINATION_HAS_LESS_THAN + 1, 0);
    expect("depot condition", GAME_COMMAND_SET_DEPOT_CONDITION, id, ORDER_CONDITION_SOURCE_HAS_MORE_THAN, 1);
    expect("uneven threshold", GAME_COMMAND_SET_DEPOT_THRESHOLD, id, 5, 0);
    expect("threshold too high", GAME_COMMAND_SET_DEPOT_THRESHOLD, id, 36, 0);
    expect("depot threshold", GAME_COMMAND_SET_DEPOT_THRESHOLD, id, 12, 1);

    order copied = *current;
    require("depot orders not copied", building_data_transfer_copy(building_get(id), 1));
    expect("clear destination", GAME_COMMAND_SET_DEPOT_DESTINATION, id, 0, 1);
    expect("change threshold", GAME_COMMAND_SET_DEPOT_THRESHOLD, id, 0, 1);
    expect_paste("depot orders onto a warehouse", warehouse, 0);
    expect_paste("paste depot orders", id, 1);
    require("depot orders not pasted", current->resource_type == copied.resource_type &&
        current->src_storage_id == copied.src_storage_id && current->dst_storage_id == copied.dst_storage_id &&
        current->condition.condition_type == copied.condition.condition_type &&
        current->condition.threshold == copied.condition.threshold);
}

static void set_up_mint_and_module_orders(void)
{
    add_working_monument(BUILDING_CITY_MINT);
    add_working_monument(BUILDING_GRAND_TEMPLE_MARS);
    building *mint = building_first_of_type(BUILDING_CITY_MINT);
    building *temple = building_first_of_type(BUILDING_GRAND_TEMPLE_MARS);
    if (!mint || !temple) {
        return;
    }
    mint->output_resource_id = RESOURCE_DENARII;
    mint->data.industry.progress = 5;
    expect("mint already making coins", GAME_COMMAND_SET_CITY_MINT_OUTPUT, mint->id, RESOURCE_DENARII, 0);
    expect("mint making pottery", GAME_COMMAND_SET_CITY_MINT_OUTPUT, mint->id, RESOURCE_POTTERY, 0);
    expect("temple minting", GAME_COMMAND_SET_CITY_MINT_OUTPUT, temple->id, RESOURCE_GOLD, 0);
    expect("mint making gold", GAME_COMMAND_SET_CITY_MINT_OUTPUT, mint->id, RESOURCE_GOLD, 1);
    require("mint output not changed", mint->output_resource_id == RESOURCE_GOLD && !mint->data.industry.progress);

    temple->monument.upgrades = 0;
    int treasury = city_finance_treasury();
    expect("module for a mint", GAME_COMMAND_ADD_MONUMENT_MODULE, mint->id, 1, 0);
    expect("third module", GAME_COMMAND_ADD_MONUMENT_MODULE, temple->id, 3, 0);
    expect("temple module", GAME_COMMAND_ADD_MONUMENT_MODULE, temple->id, 2, 1);
    expect("second temple module", GAME_COMMAND_ADD_MONUMENT_MODULE, temple->id, 1, 0);
    require("temple module not added and paid once",
        temple->monument.upgrades == 2 && city_finance_treasury() == treasury - TEMPLE_MODULE_COST);
}

// Runs after the depot orders, which leave a depot
static void set_up_depot_recall(void)
{
    const building *b = building_first_of_type(BUILDING_DEPOT);
    if (!b) {
        return;
    }
    figure *f = figure_create(FIGURE_DEPOT_CART_PUSHER, b->x, b->y, DIR_0_TOP);
    f->building_id = b->id;
    int id = f->id;
    expect("recall a depot cart", GAME_COMMAND_RECALL_DEPOT_CART, id, 0, 1);
    require("cart not recalled", f->action_state == FIGURE_ACTION_244_DEPOT_CART_PUSHER_CANCEL_ORDER);
    figure_delete(f);
    expect("recall a cart that is gone", GAME_COMMAND_RECALL_DEPOT_CART, id, 0, 0);
}

static void set_up_games_and_race_bet(void)
{
    if (!city_festival_games_active() && !city_festival_games_planning_time() && !city_festival_games_cooldown()) {
        add_working_monument(BUILDING_COLOSSEUM);
        city_emperor_add_personal_savings(GAMES_SAVINGS);
        // a new warehouse, so that there is room however full the city is
        add_warehouse();
        require("no room for the games' goods",
            store_goods(RESOURCE_WHEAT, city_games_resource_cost(IMPERIAL_GAMES, RESOURCE_WHEAT)) &&
            store_goods(RESOURCE_OIL, city_games_resource_cost(IMPERIAL_GAMES, RESOURCE_OIL)));
        require("games cannot be held", city_games_can_hold(IMPERIAL_GAMES));
        expect("hold games", GAME_COMMAND_HOLD_GAMES, IMPERIAL_GAMES, 0, 1);
        require("games not planned", city_festival_games_planning_time() &&
            city_festival_selected_game_id() == IMPERIAL_GAMES);
        expect("hold games twice or without goods", GAME_COMMAND_HOLD_GAMES, IMPERIAL_GAMES, 0, 0);
    }
    city_emperor_add_personal_savings(GAMES_SAVINGS);
    int already = city_emperor_personal_savings() != city_emperor_spendable_savings();
    expect("race bet", GAME_COMMAND_PLACE_RACE_BET, BLUE_HORSE, 10, !already);
    expect("second race bet", GAME_COMMAND_PLACE_RACE_BET, RED_HORSE, 10, 0);
}

static void check_pasted_storage_orders(void)
{
    building *b = building_first_of_type(BUILDING_WAREHOUSE);
    if (!b) {
        return;
    }
    int id = b->id;
    building_storage copied = *building_storage_get(b->storage_id);
    require("storage orders not copied", building_data_transfer_copy(b, 1));
    expect("accept nothing before pasting", GAME_COMMAND_SET_STORAGE_ALL_STATES, id, 0, 1);
    expect("block nobody", GAME_COMMAND_SET_STORAGE_PERMISSION, id,
        GAME_COMMAND_PAIR(BUILDING_STORAGE_PERMISSION_TRADERS, 0), 1);
    expect_paste("paste onto no building", 0, 0);
    expect("paste of nothing", GAME_COMMAND_PASTE_BUILDING_SETTINGS, id, 0, 0);
    expect_paste("paste storage orders", id, 1);
    const building_storage *pasted = building_storage_get(building_get(id)->storage_id);
    int same = pasted->empty_all == copied.empty_all && pasted->permissions == copied.permissions;
    for (int r = 0; r < RESOURCE_MAX; r++) {
        same &= pasted->resource_state[r].state == copied.resource_state[r].state &&
            pasted->resource_state[r].quantity == copied.resource_state[r].quantity;
    }
    require("storage orders not pasted", same);
}

// Pastes each building's settings onto the one before of its kind, which must then copy the same.
// Depot orders lose what no longer fits, so they are checked apart.
static void check_pasting_every_kind(void)
{
    int previous[BUILDING_TYPE_MAX] = { 0 };
    int pasted[DATA_TYPE_RAW_RESOURCE_PRODUCER + 1] = { 0 };
    for (int id = 1; id < building_count(); id++) {
        building *b = building_get(id);
        building_data_type kind = building_data_transfer_data_type_from_building_type(b->type);
        if (kind == DATA_TYPE_NOT_SUPPORTED || kind == DATA_TYPE_DEPOT || b->state != BUILDING_STATE_IN_USE ||
            !building_data_transfer_copy(b, 1)) {
            continue;
        }
        int target = previous[b->type] ? previous[b->type] : id;
        previous[b->type] = id;
        game_command command = { GAME_COMMAND_PASTE_BUILDING_SETTINGS, { target } };
        building_data_transfer_pack(&command.args[1]);
        int32_t copied[BUILDING_DATA_TRANSFER_WORDS];
        if (!game_command_execute(&command) || !building_data_transfer_copy(building_get(target), 1)) {
            continue; // not a building that takes orders
        }
        building_data_transfer_pack(copied);
        require("settings changed on the way", !memcmp(copied, &command.args[1], sizeof(copied)));
        pasted[kind]++;
    }
    if (data.print) {
        for (int kind = DATA_TYPE_NOT_SUPPORTED + 1; kind <= DATA_TYPE_RAW_RESOURCE_PRODUCER; kind++) {
            printf("FIXTURE settings of kind %d pasted: %d\n", kind, pasted[kind]);
        }
    }
}

// The run keeps the map turned around
static void set_up_rotation(void)
{
    int orientation = city_view_orientation();
    int turned = (orientation + DIR_2_RIGHT) % DIR_8_NONE;
    expect("turn to where the map is", GAME_COMMAND_SET_MAP_ORIENTATION, orientation, 0, 0);
    expect("turn to a diagonal", GAME_COMMAND_SET_MAP_ORIENTATION, DIR_1_TOP_RIGHT, 0, 0);
    expect("turn too far", GAME_COMMAND_SET_MAP_ORIENTATION, DIR_8_NONE, 0, 0);
    expect("negative turn", GAME_COMMAND_SET_MAP_ORIENTATION, -DIR_2_RIGHT, 0, 0);
    expect("turn left", GAME_COMMAND_SET_MAP_ORIENTATION, turned, 0, 1);
    require("map not turned", city_view_orientation() == turned);
    expect("turn back", GAME_COMMAND_SET_MAP_ORIENTATION, orientation, 0, 1);
    require("map not turned back", city_view_orientation() == orientation);
    turned = (orientation + DIR_4_BOTTOM) % DIR_8_NONE;
    expect("turn around", GAME_COMMAND_SET_MAP_ORIENTATION, turned, 0, 1);
    require("map not turned around", city_view_orientation() == turned);
}

static void win_the_city(void)
{
    city_victory_force_win();
    city_victory_check();
}

static void require_standing_still(const char *what)
{
    int tick = game_time_tick();
    int day = game_time_day();
    game_tick_run();
    require(what, city_victory_holds_city() && game_time_tick() == tick && game_time_day() == day);
}

static void ignore_command(const game_command *command)
{}

// The run goes on governing the city after the victory
static void set_up_victory(void)
{
    int may_continue = !game_campaign_is_original() || scenario_campaign_rank() >= 2;
    expect("accept without a victory", GAME_COMMAND_ACCEPT_VICTORY, 0, 0, 0);
    expect("go on governing without a victory", GAME_COMMAND_CONTINUE_GOVERNING, 24, 0, 0);
    // with a handler set, looking the mission up leaves the city alone
    game_command_set_handler(ignore_command);
    const campaign_mission_info *mission = game_campaign_get_current_mission(scenario_campaign_mission());
    int next_rank = mission ? mission->next_rank : CAMPAIGN_NO_RANK;
    game_command_set_handler(0);
    win_the_city();
    require("no victory to decide on", city_victory_awaits_decision());
    require_standing_still("city ran on before the decision");
    expect("govern for another time", GAME_COMMAND_CONTINUE_GOVERNING, 12, 0, 0);
    expect("go on governing", GAME_COMMAND_CONTINUE_GOVERNING, 24, 0, may_continue);
    if (may_continue) {
        require("not governing on", city_victory_has_won() && !city_victory_holds_city());
        expect("go on governing twice", GAME_COMMAND_CONTINUE_GOVERNING, 24, 0, 0);
        win_the_city();
    }
    expect("accept the victory", GAME_COMMAND_ACCEPT_VICTORY, 0, 0, 1);
    require("victory not accepted", !city_victory_holds_city());
    require("governor not promoted",
        next_rank < 0 || next_rank > 10 || city_emperor_rank() == next_rank);
    expect("accept twice", GAME_COMMAND_ACCEPT_VICTORY, 0, 0, 0);
    expect("go on governing after accepting", GAME_COMMAND_CONTINUE_GOVERNING, 60, 0, 0);
    city_victory_check();
    require_standing_still("city ran on after the mission");
    city_victory_reset();
    window_city_show();
}

static void expect_cheat(const char *what, game_cheat_type cheat, int value0, int value1, int applies)
{
    game_command command = { GAME_COMMAND_CHEAT, { cheat, value0, value1 } };
    int applied = game_command_execute(&command);
    if (data.print) {
        printf("FIXTURE %s: %s\n", what, applied ? "applied" : "refused");
    }
    if (applied != applies) {
        fprintf(stderr, "headless: fixture '%s' should have been %s\n", what, applies ? "applied" : "refused");
        data.failed = 1;
    }
}

// Cheats that set something no saved game holds would stay set for the next run, so they are only refused here
static void set_up_cheats(void)
{
    int treasury = city_finance_treasury();
    expect_cheat("cheat money", GAME_CHEAT_ADD_MONEY, 500, 0, 1);
    require("no money added", city_finance_treasury() == treasury + 500);
    expect_cheat("cheat too much money", GAME_CHEAT_ADD_MONEY, INT32_MAX, 0, 0);
    expect_cheat("no such cheat", GAME_CHEAT_MAX, 0, 0, 0);
    expect_cheat("negative cheat", -1, 0, 0, 0);
    expect_cheat("blessing of no god", GAME_CHEAT_BLESSING, GOD_ALL + 1, 0, 0);
    expect_cheat("curse of no god", GAME_CHEAT_CURSE, -1, 0, 0);
    expect_cheat("blessing", GAME_CHEAT_BLESSING, GOD_CERES, 0, 1);
    expect_cheat("curse", GAME_CHEAT_CURSE, GOD_VENUS, 0, 1);
    expect_cheat("invasion of nobody", GAME_CHEAT_INVASION, INVASION_TYPE_ENEMY_ARMY, 0, 0);
    expect_cheat("destroy no building", GAME_CHEAT_DESTROY_BUILDING, 0, 0, 0);
    expect_cheat("destroy a building beyond the last", GAME_CHEAT_DESTROY_BUILDING, building_count(), 0, 0);
    expect_cheat("monument phase beyond any", GAME_CHEAT_MONUMENT_PHASE, 100, 0, 0);
    expect_cheat("monument phase", GAME_CHEAT_MONUMENT_PHASE, 6, 0, 1);
    expect_cheat("monument resources of no resource", GAME_CHEAT_MONUMENT_RESOURCES, BUILDING_ORACLE, 1, 0);
    expect_cheat("advance a year", GAME_CHEAT_ADVANCE_YEAR, 0, 0, 1);
    expect_cheat("incite a riot", GAME_CHEAT_INCITE_RIOT, 0, 0, 1);
    expect_cheat("fill markets", GAME_CHEAT_FILL_MARKETS, 0, 0, 1);
    expect_cheat("cheat a victory", GAME_CHEAT_WIN, 0, 0, 1);
    city_victory_reset();
    game_command_set_handler(ignore_command);
    expect_cheat("shared city: more legions", GAME_CHEAT_UNLOCK_LEGIONS, 0, 0, 0);
    expect_cheat("shared city: legions eat nothing", GAME_CHEAT_NO_LEGION_CONSUMPTION, 0, 0, 0);
    expect_cheat("shared city: no invasions", GAME_CHEAT_NO_INVASIONS, 0, 0, 0);
    game_command_set_handler(0);
    require("cheat flags set", !game_cheat_extra_legions() && !game_cheat_disabled_invasions() &&
        !game_cheat_disabled_legions_consumption());
}

// A player without the campaign's files keeps the name the city came with, for later saves, and
// the cities must not differ by the name
static void check_campaign_files_not_needed(void)
{
    int was_active = game_campaign_is_active();
    char name[FILE_NAME_MAX];
    snprintf(name, FILE_NAME_MAX, "%s", game_campaign_get_name());
    if (!was_active) {
        game_campaign_load(CAMPAIGN_ORIGINAL_NAME);
    }
    uint64_t with_campaign = coop_state_hash();
    game_campaign_suspend();
    require("city differs without the campaign's files", coop_state_hash() == with_campaign);
    const char *absent = "no such campaign";
    require("campaign without files loaded", !game_campaign_load(absent));
    game_campaign_drop_suspended();
    require("name of a campaign without files lost", strcmp(game_campaign_get_name(), absent) == 0);
    game_campaign_suspend();
    require("name kept for the next city", !*game_campaign_get_name());
    game_campaign_restore();
    require("name not restored", strcmp(game_campaign_get_name(), absent) == 0);
    game_campaign_load(name);
}

int game_headless_fixtures_apply(int print)
{
    data.print = print;
    data.failed = 0;
    set_up_trade_policy("land", LAND_TRADE_POLICY, BUILDING_CARAVANSERAI);
    set_up_trade_policy("sea", SEA_TRADE_POLICY, BUILDING_LIGHTHOUSE);
    set_up_money_request();
    set_up_goods_request(RESOURCE_POTTERY);
    set_up_goods_request(RESOURCE_WHEAT);
    set_up_legion_orders();
    set_up_distant_battle();
    set_up_storage_orders();
    set_up_distribution_orders();
    check_refused_orders();
    check_pasted_storage_orders();
    set_up_depot_orders();
    set_up_mint_and_module_orders();
    set_up_depot_recall();
    set_up_games_and_race_bet();
    check_pasting_every_kind();
    set_up_rotation();
    set_up_victory();
    set_up_cheats();
    check_campaign_files_not_needed();
    require("files shared between players", game_headless_fixtures_check_files());
    fflush(stdout);
    return !data.failed;
}
