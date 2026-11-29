#include "cheats.h"

#include "building/building.h"
#include "building/construction.h"
#include "building/destruction.h"
#include "building/market.h"
#include "building/menu.h"
#include "building/monument.h"
#include "building/type.h"
#include "city/constants.h"
#include "city/gods.h"
#include "city/finance.h"
#include "city/data_private.h"
#include "city/sentiment.h"
#include "city/victory.h"
#include "city/warning.h"
#include "core/config.h"
#include "core/lang.h"
#include "core/string.h"
#include "empire/city.h"
#include "figure/figure.h"
#include "figuretype/crime.h"
#include "game/command.h"
#include "game/resource.h"
#include "game/tick.h"
#include "graphics/color.h"
#include "graphics/font.h"
#include "graphics/text.h"
#include "graphics/weather.h"
#include "graphics/window.h"
#include "scenario/data.h"
#include "scenario/invasion.h"
#include "scenario/property.h"
#include "scenario/scenario.h"
#include "scenario/types.h"
#include "translation/translation.h"
#include "window/building_info.h"
#include "window/city.h"
#include "window/console.h"
#include "window/editor/attributes.h"
#include "window/editor/scenario_events.h"
#include "window/plain_message_dialog.h"

#include <string.h>

#define MAX_CHEATED_MONEY 1000000000
#define MAX_CHEATED_PHASE 6

static int map_editor_warning_shown;

static void game_cheat_add_money(uint8_t *);
static void game_cheat_start_invasion(uint8_t *);
static void game_cheat_advance_year(uint8_t *);
static void game_cheat_cast_blessing(uint8_t *);
static void game_cheat_show_tooltip(uint8_t *);
static void game_cheat_kill_all(uint8_t *);
static void game_cheat_finish_monuments(uint8_t *);
static void game_cheat_set_monument_phase(uint8_t *);
static void game_cheat_unlock_all_buildings(uint8_t *);
static void game_cheat_incite_riot(uint8_t *);
static void game_cheat_cast_curse(uint8_t *);
static void game_cheat_make_buildings_invincible(uint8_t *);
static void game_cheat_change_climate(uint8_t *);
static void game_cheat_unlock_legions(uint8_t *);
static void game_cheat_disable_legions_consumption(uint8_t *);
static void game_cheat_disable_invasions(uint8_t *);
static void game_cheat_change_weather(uint8_t *);
static void game_cheat_destroy_building(uint8_t *);
static void game_cheat_change_monument_resources(uint8_t *args);
static void game_cheat_fill_markets(uint8_t *args);

static void (*const execute_command[])(uint8_t *args) = {
    game_cheat_add_money,
    game_cheat_start_invasion,
    game_cheat_advance_year,
    game_cheat_cast_blessing,
    game_cheat_show_tooltip,
    game_cheat_kill_all,
    game_cheat_finish_monuments,
    game_cheat_set_monument_phase,
    game_cheat_unlock_all_buildings,
    game_cheat_incite_riot,
    game_cheat_show_custom_events,
    game_cheat_show_editor,
    game_cheat_cast_curse,
    game_cheat_make_buildings_invincible,
    game_cheat_change_climate,
    game_cheat_unlock_legions,
    game_cheat_disable_legions_consumption,
    game_cheat_disable_invasions,
    game_cheat_change_weather,
    game_cheat_destroy_building,
    game_cheat_change_monument_resources,
    game_cheat_fill_markets
};

static const char *commands[] = {
    "addmoney",                 // syntax: addmoney <amount>
    "startinvasion",            // syntax: startinvasion <invasion_type> <size> <invasion_point>
    "nextyear",
    "blessing",                 // syntax: blessing <god_id>
    "showtooltip",              // syntax: showtooltip <type/disabled>
    "killall",
    "finishmonuments",
    "monumentphase",            // syntax: monumentphase <phase>
    "whathaveromansdoneforus",
    "nike",
    "debug.customevents",
    "debug.showeditor",
    "curse",                    // syntax: curse <god_id> <is_major>
    "romanconcrete",
    "globalwarming",            // syntax: globalwarming <climate>
    "ihaveanarmy",
    "breadandfish",
    "leavemealone",
    "weather",                  // syntax: weather <weather_type> <intensity>
    "destroy",                  // syntax: destroy <building_id> <destruction_type>
    "arbeitszeitbetrug",        // syntax: arbeitszeitbetrug <building_type> <stage> <resource> <amount>
    "fattestladies"
};

#define NUMBER_OF_COMMANDS sizeof (commands) / sizeof (commands[0])

static struct {
    int is_cheating;
    int tooltip_enabled;
    int extra_legions_unlocked;
    int disabled_legions_consumption;
    int disabled_invasions;
    int filled_markets;
} data;

static int parse_word(uint8_t *string, uint8_t *word)
{
    int count = 0;
    while (*string && *string != ' ') {
        *word = *string;
        word++;
        string++;
        count++;
    }
    *word = 0;
    return count + 1;
}
// return value is next argument index
static int parse_integer(uint8_t *string, int *value)
{
    if (!string || !value) {
        return 0;
    }
    uint8_t copy[MAX_COMMAND_SIZE];
    int count = 0;
    while (*string && *string != ' ' && count < MAX_COMMAND_SIZE - 1) {
        copy[count] = *string;
        count++;
        string++;
    }
    copy[count] = 0;
    *value = string_to_int(copy);
    return count + 1;
}

void game_cheat_activate(void)
{
    if (window_is(WINDOW_BUILDING_INFO)) {
        building_type b_type = window_building_info_get_building_type();
        switch (b_type) { //add more buildings to prevent debugging softlock
            case BUILDING_WELL:
            case BUILDING_FOUNTAIN:
                data.is_cheating = 1;
                break;
            default:
                data.is_cheating = 0;
                break;
        }
    } else if (data.is_cheating && window_is(WINDOW_MESSAGE_DIALOG)) {
        data.is_cheating = 2;
        game_command_issue_cheat(GAME_CHEAT_ENEMY_ARMY, 0);
    } else {
        data.is_cheating = 0;
    }
}

int game_cheat_tooltip_enabled(void)
{
    if (config_get(CONFIG_DEBUG_START_WITH_TOOLTIP)) {
        data.tooltip_enabled = (config_get(CONFIG_DEBUG_START_WITH_TOOLTIP));
    }
    return data.tooltip_enabled;
}

void game_cheat_money(void)
{
    if (data.is_cheating) {
        game_command_issue_cheat(GAME_CHEAT_TREASURY, 0);
        window_invalidate();
    }
}

void game_cheat_victory(void)
{
    if (data.is_cheating) {
        game_command_issue_cheat(GAME_CHEAT_WIN, 0);
    }
}

void game_cheat_breakpoint(void)
{
    if (data.is_cheating) {
    }
}

void game_cheat_console(void)
{
    if (data.is_cheating) {
        building_construction_clear_type();
        window_city_show();
        window_console_show();
    }
}

static void parse_values(uint8_t *args, int *values, int count)
{
    int index = 0;
    for (int i = 0; i < count; i++) {
        index += parse_integer(args + index, &values[i]);
    }
}

static void show_warning(translation_key key)
{
    city_warning_show_custom(lang_get_string(CUSTOM_TRANSLATION, key), NEW_WARNING_SLOT);
}

static void game_cheat_add_money(uint8_t *args)
{
    int values[GAME_CHEAT_VALUES] = { 0 };
    parse_values(args, values, 1);
    game_command_issue_cheat(GAME_CHEAT_ADD_MONEY, values);
    window_invalidate();
    show_warning(TR_CHEAT_ADDED_MONEY);
}

static void game_cheat_start_invasion(uint8_t *args)
{
    int values[GAME_CHEAT_VALUES] = { 0 };
    parse_values(args, values, 3);
    game_command_issue_cheat(GAME_CHEAT_INVASION, values);
    show_warning(TR_CHEAT_STARTED_INVASION);
}

static void game_cheat_advance_year(uint8_t *args)
{
    game_command_issue_cheat(GAME_CHEAT_ADVANCE_YEAR, 0);
    show_warning(TR_CHEAT_YEAR_ADVANCED);
}

static void game_cheat_cast_blessing(uint8_t *args)
{
    int values[GAME_CHEAT_VALUES] = { 0 };
    parse_values(args, values, 1);
    game_command_issue_cheat(GAME_CHEAT_BLESSING, values);
    show_warning(TR_CHEAT_CASTED_BLESSING);
}

static void game_cheat_cast_curse(uint8_t *args)
{
    int values[GAME_CHEAT_VALUES] = { 0 };
    parse_values(args, values, 2);
    game_command_issue_cheat(GAME_CHEAT_CURSE, values);
    show_warning(TR_CHEAT_CASTED_CURSE);
}

static void game_cheat_make_buildings_invincible(uint8_t *args)
{
    game_command_issue_cheat(GAME_CHEAT_FIREPROOF, 0);
    show_warning(TR_CHEAT_BUILDINGS_INVINCIBLE);
}

static void game_cheat_change_climate(uint8_t *args)
{
    int values[GAME_CHEAT_VALUES] = { 0 };
    parse_values(args, values, 1);
    game_command_issue_cheat(GAME_CHEAT_CLIMATE, values);
    show_warning(TR_CHEAT_CLIMATE_CHANGE);
}

static void game_cheat_show_tooltip(uint8_t *args)
{
    // correct syntax = showtooltip <type/disabled>
    parse_integer(args, &data.tooltip_enabled);
    show_warning(TR_CHEAT_TOGGLE_TOOLTIPS);
}

static void game_cheat_kill_all(uint8_t *args)
{
    game_command_issue_cheat(GAME_CHEAT_KILL_ALL, 0);
    show_warning(TR_CHEAT_KILLED_ALL_WALKERS);
}

static void game_cheat_finish_monuments(uint8_t *args)
{
    game_command_issue_cheat(GAME_CHEAT_FINISH_MONUMENTS, 0);
    show_warning(TR_CHEAT_FINISHED_MONUMENTS);
}

static void game_cheat_set_monument_phase(uint8_t *args)
{
    int values[GAME_CHEAT_VALUES] = { 0 };
    parse_values(args, values, 1);
    game_command_issue_cheat(GAME_CHEAT_MONUMENT_PHASE, values);
    show_warning(TR_CHEAT_UPDATED_MONUMENTS);
}

static void game_cheat_unlock_all_buildings(uint8_t *args)
{
    game_command_issue_cheat(GAME_CHEAT_UNLOCK_BUILDINGS, 0);
    show_warning(TR_CHEAT_UNLOCKED_ALL_BUILDINGS);
}

static void game_cheat_unlock_legions(uint8_t *args)
{
    if (game_command_is_passed_on()) {
        return;
    }
    game_command_issue_cheat(GAME_CHEAT_UNLOCK_LEGIONS, 0);
    show_warning(TR_CHEAT_UNLOCK_LEGIONS);
}

static void game_cheat_disable_legions_consumption(uint8_t *args)
{
    if (game_command_is_passed_on()) {
        return;
    }
    game_command_issue_cheat(GAME_CHEAT_NO_LEGION_CONSUMPTION, 0);
    show_warning(TR_CHEAT_DISABLE_LEGIONS_CONSUMPTION);
}

static void game_cheat_disable_invasions(uint8_t *args)
{
    if (game_command_is_passed_on()) {
        return;
    }
    game_command_issue_cheat(GAME_CHEAT_NO_INVASIONS, 0);
    show_warning(TR_CHEAT_DISABLE_INVASIONS);
}

static void game_cheat_incite_riot(uint8_t *args)
{
    game_command_issue_cheat(GAME_CHEAT_INCITE_RIOT, 0);
    show_warning(TR_CHEAT_INCITED_RIOT);
}

void game_cheat_show_custom_events(uint8_t *args)
{
    if (data.is_cheating && !game_command_is_passed_on()) {
        window_editor_scenario_events_show();
    }
}

void game_cheat_show_editor(uint8_t *args)
{
    if (data.is_cheating && !game_command_is_passed_on()) {
        window_editor_attributes_show();
        if (!map_editor_warning_shown) {
            window_plain_message_dialog_show(TR_CHEAT_EDITOR_WARNING_TITLE, TR_CHEAT_EDITOR_WARNING_TEXT, 1);
            map_editor_warning_shown = 1;
        }
    }
}

static void game_cheat_change_weather(uint8_t *args)
{
    // correct syntax = weather <weather_type> <intensity>
    int weather = WEATHER_NONE; //is actually weather type so either 0(WEATHER_NONE), 1(RAIN), 2(SNOW), 3(SAND)
    int intensity = 0; //note that intesity only changes particles for Thunder set weather to rain with intesity higher ca. 900, rain sounds start at 500
    int index = parse_integer(args, &weather);
    parse_integer(args + index, &intensity);
    if (weather > WEATHER_SAND) {
        weather = WEATHER_NONE;
    }
    set_weather(1, intensity, weather);
    show_warning(TR_CHEAT_CHANGE_WEATHER);
}

static void game_cheat_destroy_building(uint8_t *args)
{
    int values[GAME_CHEAT_VALUES] = { 0 };
    parse_values(args, values, 2);
    game_command_issue_cheat(GAME_CHEAT_DESTROY_BUILDING, values);
    show_warning(TR_CHEAT_DESTROYED_BUILDING);
}

static void game_cheat_change_monument_resources(uint8_t *args)
{
    if (game_command_is_passed_on()) {
        return;
    }
    int values[GAME_CHEAT_VALUES] = { 0 };
    parse_values(args, values, 4);
    game_command_issue_cheat(GAME_CHEAT_MONUMENT_RESOURCES, values);
    show_warning(TR_CHEAT_CHANGED_MONUMENT_RESOURCES);
}

static void game_cheat_fill_markets(uint8_t *args)
{
    if (game_command_is_passed_on()) {
        return;
    }
    game_command_issue_cheat(GAME_CHEAT_FILL_MARKETS, 0);
    show_warning(TR_CHEAT_FILL_MARKETS);
}

static int is_between(int value, int min, int max)
{
    return value >= min && value <= max;
}

static void incite_riot(void)
{
    city_data.sentiment.value = 0;
    city_sentiment_change_happiness(-100);
    figure_generate_criminals();
    city_data.sentiment.value = 50;
    city_sentiment_change_happiness(50);
}

static int destroy_building(int building_id, int destroy_type)
{
    if (!is_between(building_id, 1, building_count() - 1) || !is_between(destroy_type, 0, 3)) {
        return 0;
    }
    building *b = building_get(building_id);
    if (b->state != BUILDING_STATE_IN_USE) {
        return 0;
    }
    switch (destroy_type) {
        case 0:
            building_destroy_by_collapse(b);
            break;
        case 1:
            building_destroy_by_fire(b);
            break;
        case 2:
            building_destroy_without_rubble(b);
            break;
        default:
            building_destroy_by_earthquake(b);
            break;
    }
    return 1;
}

static int set_monument_resources(int type, int stage, int resource, int amount)
{
    if (!is_between(type, BUILDING_NONE + 1, BUILDING_TYPE_MAX - 1) || stage < 1 ||
        !is_between(resource, RESOURCE_MIN, RESOURCE_MAX - 1) || !is_between(amount, 0, 30000) ||
        stage >= building_monument_phases(type)) {
        return 0;
    }
    building_monument_stage_resource_set(type, stage - 1, resource, amount);
    return 1;
}

int game_cheat_execute(int cheat, const int *values, int shared)
{
    if (shared && cheat >= GAME_CHEAT_FILL_MARKETS) {
        return 0;
    }
    switch (cheat) {
        case GAME_CHEAT_TREASURY:
            city_finance_process_cheat();
            return 1;
        case GAME_CHEAT_WIN:
            city_victory_force_win();
            return 1;
        case GAME_CHEAT_ENEMY_ARMY:
            scenario_invasion_start_from_cheat();
            return 1;
        case GAME_CHEAT_ADD_MONEY:
            if (!is_between(values[0], -MAX_CHEATED_MONEY, MAX_CHEATED_MONEY) ||
                !is_between(city_finance_treasury(), -MAX_CHEATED_MONEY, MAX_CHEATED_MONEY)) {
                return 0;
            }
            city_finance_process_console(values[0]);
            return 1;
        case GAME_CHEAT_INVASION:
            if (!is_between(values[0], INVASION_TYPE_LOCAL_UPRISING, INVASION_TYPE_MARS_NATIVES) ||
                !is_between(values[1], 1, 10000) || !is_between(values[2], 0, MAX_INVASION_POINTS)) {
                return 0;
            }
            scenario_invasion_start_from_console(values[0], values[1], values[2]);
            return 1;
        case GAME_CHEAT_ADVANCE_YEAR:
            game_tick_cheat_year();
            return 1;
        case GAME_CHEAT_BLESSING:
            if (!is_between(values[0], 0, GOD_ALL)) {
                return 0;
            }
            city_god_blessing(values[0]);
            return 1;
        case GAME_CHEAT_CURSE:
            if (!is_between(values[0], 0, GOD_ALL) || !is_between(values[1], 0, 1)) {
                return 0;
            }
            city_god_curse(values[0], values[1]);
            return 1;
        case GAME_CHEAT_KILL_ALL:
            figure_kill_all();
            return 1;
        case GAME_CHEAT_FINISH_MONUMENTS:
            building_monument_finish_monuments();
            return 1;
        case GAME_CHEAT_MONUMENT_PHASE:
            if (!is_between(values[0], MONUMENT_START, MAX_CHEATED_PHASE)) {
                return 0;
            }
            building_monuments_set_construction_phase(values[0]);
            return 1;
        case GAME_CHEAT_UNLOCK_BUILDINGS:
            building_menu_enable_all();
            empire_unlock_all_resources();
            scenario_unlock_all_buildings();
            return 1;
        case GAME_CHEAT_INCITE_RIOT:
            incite_riot();
            return 1;
        case GAME_CHEAT_FIREPROOF:
            building_make_immune_cheat();
            return 1;
        case GAME_CHEAT_CLIMATE:
            scenario_change_climate(values[0]);
            return 1;
        case GAME_CHEAT_DESTROY_BUILDING:
            return destroy_building(values[0], values[1]);
        case GAME_CHEAT_FILL_MARKETS:
            building_market_fill_markets();
            data.filled_markets = 1;
            return 1;
        case GAME_CHEAT_UNLOCK_LEGIONS:
            data.extra_legions_unlocked = 1;
            return 1;
        case GAME_CHEAT_NO_LEGION_CONSUMPTION:
            data.disabled_legions_consumption = 1;
            return 1;
        case GAME_CHEAT_NO_INVASIONS:
            data.disabled_invasions = 1;
            scenario_invasion_clear();
            return 1;
        case GAME_CHEAT_MONUMENT_RESOURCES:
            return set_monument_resources(values[0], values[1], values[2], values[3]);
        default:
            return 0;
    }
}

int game_cheat_filled_markets(void)
{
    // switched on before sharing the city, it would hold on this machine only
    return data.filled_markets && !game_command_is_passed_on();
}

void game_cheat_reset_markets_filled(void)
{
    data.filled_markets = 0;
}

void game_cheat_parse_command(uint8_t *command)
{
    uint8_t command_to_call[MAX_COMMAND_SIZE];
    int next_arg = parse_word(command, command_to_call);
    for (int i = 0; i < NUMBER_OF_COMMANDS; i++) {
        if (strcmp((char *) command_to_call, commands[i]) == 0) {
            (*execute_command[i])(command + next_arg);
        }
    }
}
int game_cheat_extra_legions(void)
{
    return data.extra_legions_unlocked && !game_command_is_passed_on();
}
int game_cheat_disabled_legions_consumption(void)
{
    return data.disabled_legions_consumption && !game_command_is_passed_on();
}
int game_cheat_disabled_invasions(void)
{
    return data.disabled_invasions && !game_command_is_passed_on();
}
