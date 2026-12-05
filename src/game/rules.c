#include "rules.h"

#include "game/settings.h"

// Autosaves stay each player's own: they do not change the city
static const config_key RULES[] = {
    CONFIG_GP_FIX_IMMIGRATION_BUG,
    CONFIG_GP_FIX_100_YEAR_GHOSTS,
    CONFIG_GP_CH_MAX_GRAND_TEMPLES,
    CONFIG_GP_CH_JEALOUS_GODS,
    CONFIG_GP_CH_GLOBAL_LABOUR,
    CONFIG_GP_CH_RETIRE_AT_60,
    CONFIG_GP_CH_FIXED_WORKERS,
    CONFIG_GP_CH_WOLVES_BLOCK,
    CONFIG_GP_CH_NO_SUPPLIER_DISTRIBUTION,
    CONFIG_GP_CH_GETTING_GRANARIES_GO_OFFROAD,
    CONFIG_GP_CH_GRANARIES_GET_DOUBLE,
    CONFIG_GP_CH_ALLOW_EXPORTING_FROM_GRANARIES,
    CONFIG_GP_CH_TOWER_SENTRIES_GO_OFFROAD,
    CONFIG_GP_CH_FARMS_DELIVER_CLOSE,
    CONFIG_GP_CH_DELIVER_ONLY_TO_ACCEPTING_GRANARIES,
    CONFIG_GP_CH_ALL_HOUSES_MERGE,
    CONFIG_GP_CH_RANDOM_COLLAPSES_TAKE_MONEY,
    CONFIG_GP_CH_MULTIPLE_BARRACKS,
    CONFIG_GP_CH_WAREHOUSES_DONT_ACCEPT,
    CONFIG_GP_CH_MARKETS_DONT_ACCEPT,
    CONFIG_GP_CH_WAREHOUSES_GRANARIES_OVER_ROAD_PLACEMENT,
    CONFIG_GP_CH_HOUSES_DONT_EXPAND_INTO_GARDENS,
    CONFIG_GP_CH_MONUMENTS_BOOST_CULTURE_RATING,
    CONFIG_GP_CH_DISABLE_INFINITE_WOLVES_SPAWNING,
    CONFIG_GP_CH_ROAMERS_DONT_SKIP_CORNERS,
    CONFIG_GP_CH_AUTO_KILL_ANIMALS,
    CONFIG_GP_CH_GATES_DEFAULT_TO_PASS_ALL_WALKERS,
    CONFIG_GP_CH_ADVANCED_TAX_WAGE_SENTIMENT_CONTRIBUTION,
    CONFIG_GP_CARAVANS_MOVE_OFF_ROAD,
    CONFIG_GP_STORAGE_INCREMENT_4,
    CONFIG_GP_CH_PATRICIAN_DEVOLUTION_FIX,
    CONFIG_GP_CH_ENABLE_GETTING_WHILE_STOCKPILED,
    CONFIG_GP_CH_CART_DEPOT_ADVANCED,
    CONFIG_GP_CH_STORAGE_REQUESTS_RESPECT_MAINTAIN,
    CONFIG_GP_CH_MARKET_RANGE,
    CONFIG_GP_CH_HOUSING_PRE_MERGE_VACANT_LOTS,
    CONFIG_GP_CH_ALWAYS_DESTROY_BRIDGES,
    CONFIG_GP_CH_GRANARY_DEFAULT_TO_PASS_ALL_WALKERS,
    CONFIG_GP_CH_WAREHOUSE_DEFAULT_TO_PASS_ALL_WALKERS,
    CONFIG_GP_CH_HOUSING_DO_NOT_SPAWN_PLEBIANS,
    CONFIG_GP_CH_AUTO_CLEAR_TREES,
    CONFIG_GP_CH_HOUSING_DO_NOT_SPAWN_DOGS,
    CONFIG_GP_CH_ENEMIES_RETREAT_FAST,
    CONFIG_UI_PAVED_ROADS_NEAR_GRANNARIES,
    CONFIG_UI_AUTO_DELETE_OLD_COMMON_MESSAGES,
    CONFIG_GP_CH_DEFAULT_GAME_SPEED, // the shared city slows to it when invaders come
    CONFIG_COOP_OWN_UNDO, // it decides which building slots are free; recordings made without it have 0
    CONFIG_GP_FIX_SHARED_RUBBLE, // with 0, as in older recordings, a game plays as it was played
    CONFIG_GP_FIX_AQUEDUCT_REPAIR, // likewise
    CONFIG_COOP_OWN_VIEW, // 0 in older recordings: the map turns for both players, as it was played
    CONFIG_GP_FIX_DEPOT_CART, // 0 in older recordings, as it was played
};

#define NUM_RULES (sizeof(RULES) / sizeof(RULES[0]))

// fails to compile if the rules outgrow their room
typedef char rules_fit_their_room[NUM_RULES <= GAME_RULES_VALUES ? 1 : -1];

static int forced_own_view = -1;

void game_rules_force_own_view(int on)
{
    forced_own_view = on;
}

int game_rules_own_view_is_forced(void)
{
    return forced_own_view >= 0;
}

void game_rules_write(buffer *buf)
{
    buffer_write_i32(buf, setting_own_difficulty());
    buffer_write_i32(buf, setting_own_gods_enabled());
    for (unsigned int i = 0; i < NUM_RULES; i++) {
        int forced = RULES[i] == CONFIG_COOP_OWN_VIEW && forced_own_view >= 0;
        buffer_write_i32(buf, forced ? forced_own_view : config_get_own(RULES[i]));
    }
    // the rest of the block is unused
    for (unsigned int i = NUM_RULES; i < GAME_RULES_VALUES; i++) {
        buffer_write_i32(buf, 0);
    }
}

int game_rules_use(buffer *buf)
{
    int difficulty = buffer_read_i32(buf);
    int gods_enabled = buffer_read_i32(buf);
    if (difficulty < DIFFICULTY_VERY_EASY || difficulty > DIFFICULTY_VERY_HARD ||
        gods_enabled < 0 || gods_enabled > 1) {
        return 0;
    }
    setting_use_shared_rules(difficulty, gods_enabled);
    for (unsigned int i = 0; i < NUM_RULES; i++) {
        int value = buffer_read_i32(buf);
        config_use_shared(RULES[i], RULES[i] == CONFIG_COOP_OWN_VIEW && forced_own_view >= 0 ? forced_own_view : value);
    }
    return 1;
}

void game_rules_restore(void)
{
    setting_restore_own_rules();
    config_restore_own();
}
