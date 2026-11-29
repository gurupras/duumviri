#include "command.h"

#include "city/constants.h"
#include "city/emperor.h"
#include "city/festival.h"
#include "city/finance.h"
#include "city/gods.h"
#include "city/labor.h"
#include "city/ratings.h"
#include "city/victory.h"

#define LABOR_CATEGORIES 9
#define SALARY_RANKS 11
#define MAX_TAX_PERCENTAGE 25
#define MAX_WAGES 100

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
    if (amount < 0) {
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
        default:
            return 0;
    }
}

void game_command_issue(game_command_type type, int arg0, int arg1)
{
    game_command command = { type, { arg0, arg1 } };
    game_command_execute(&command);
}
