#include "headless_coop.h"

#include "building/building.h"
#include "building/construction.h"
#include "building/construction_clear.h"
#include "city/finance.h"
#include "city/population.h"
#include "city/victory.h"
#include "city/view.h"
#include "game/orientation.h"
#include "game/rules.h"
#include "core/buffer.h"
#include "core/config.h"
#include "core/file.h"
#include "core/random.h"
#include "core/string.h"
#include "core/time.h"
#include "empire/empire.h"
#include "game/animation.h"
#include "game/command.h"
#include "game/campaign.h"
#include "game/file.h"
#include "game/headless_coop_builds.h"
#include "game/headless_coop_saves.h"
#include "game/settings.h"
#include "game/state.h"
#include "game/system.h"
#include "game/tick.h"
#include "game/time.h"
#include "graphics/font.h"
#include "graphics/text.h"
#include "graphics/window.h"
#include "map/bookmark.h"
#include "map/grid.h"
#include "net/coop.h"
#include "net/coop_name.h"
#include "platform/renderer.h"
#include "translation/translation.h"
#include "window/city.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define FRAMES_PER_COMMAND 3
#define FRAMES_PER_DRAW 20
#define FRAMES_PER_DRAG_MOVE 11
#define DRAG_LENGTH 9
#define COMMANDS_PER_TURN 25
#define IDLE_LIMIT_MILLIS 60000
#define CODE_WAIT_MILLIS 20000
#define REJOIN_DELAY_MILLIS 200
// how the host lags while the guest leaves and comes back
#define LAG_STEPS 60
#define LAG_MILLIS 2000
#define TAME_FUNDS 2000
#define TAME_REPORT_STEPS 10000
#define TAME_GOVERN_MONTHS 60
#define HOST_NAME "Headless host"
#define GUEST_NAME "Headless guest"
#define RANDOM_NAMES 20000
#define HOST_SAVE "resume-host.svx"
#define GUEST_SAVE "resume-guest.svx"

static unsigned int input_seed;
static unsigned int drags;
static unsigned int builds;
static int drag_x;
static int drag_y;
static int orientation;
static unsigned int turns;
static unsigned int turns_in_drag;
// the guest checks the build menu instead of both players doing whatever comes to mind
static int checking_builds;

static const building_type DRAG_TOOLS[] = {
    BUILDING_ROAD, BUILDING_AQUEDUCT, BUILDING_WALL, BUILDING_DRAGGABLE_RESERVOIR,
    BUILDING_HOUSE_VACANT_LOT, BUILDING_CLEAR_LAND, BUILDING_PLAZA, BUILDING_GARDENS
};
// what takes nothing away from a city
static const building_type TAME_DRAG_TOOLS[] = { BUILDING_ROAD, BUILDING_HOUSE_VACANT_LOT, BUILDING_GARDENS };
// settings that cost no money and that a city lives through
static const game_command_type TAME_COMMANDS[] = {
    GAME_COMMAND_SET_LABOR_PRIORITY, GAME_COMMAND_REFRESH_CITY_FIGURES, GAME_COMMAND_REFRESH_ADVISOR,
    GAME_COMMAND_SORT_MESSAGES, GAME_COMMAND_MARK_MESSAGE_READ, GAME_COMMAND_DELETE_MESSAGE,
    GAME_COMMAND_SET_IMPORT_OVER, GAME_COMMAND_SET_EXPORT_OVER, GAME_COMMAND_SET_STORAGE_QUANTITY,
    GAME_COMMAND_SET_ROADBLOCK_PERMISSION, GAME_COMMAND_SET_BARRACKS_PRIORITY, GAME_COMMAND_MOVE_LEGION,
    GAME_COMMAND_RETURN_LEGION_HOME, GAME_COMMAND_RETURN_LEGION_TO_STANDARD, GAME_COMMAND_SET_LEGION_LAYOUT,
    GAME_COMMAND_SET_MAP_ORIENTATION, GAME_COMMAND_SET_SPEED
};
static int tame;

static int next_input(int limit)
{
    input_seed = input_seed * 1103515245u + 12345u;
    return (int) ((input_seed >> 16) % (unsigned int) limit);
}

// Arbitrary arguments in and just outside the ranges the commands accept; many are refused
static void issue_random_command(void)
{
    // few random arguments turn the map, so ask for that outright now and then
    if (!next_input(COMMANDS_PER_TURN)) {
        game_command_issue(GAME_COMMAND_SET_MAP_ORIENTATION, next_input(4) * 2, 0);
        return;
    }
    // nor for pause and speed, which only take a few values
    if (!next_input(COMMANDS_PER_TURN)) {
        // a mild player does not leave the city paused
        if (!tame && next_input(2)) {
            game_command_issue_toggle_pause();
        } else {
            game_command_issue_speed_step(next_input(2));
        }
        return;
    }
    // and each takes back what they just built now and then
    if (!next_input(COMMANDS_PER_TURN)) {
        game_command_issue_undo();
        return;
    }
    game_command_type type = tame ?
        TAME_COMMANDS[next_input(sizeof(TAME_COMMANDS) / sizeof(TAME_COMMANDS[0]))] :
        (game_command_type) next_input(GAME_COMMAND_MAX);
    // only the host may give these, and a cheated victory would stop the city for the rest of the run
    if (type == GAME_COMMAND_CHEAT || game_command_is_host_only(type)) {
        return;
    }
    int first = next_input(4) ? next_input(12) : next_input(120) - 2;
    int second = next_input(4) ? next_input(3) : next_input(105) - 2;
    game_command_issue(type, first, second);
}

// Ends the drag the way a player letting go of it does, saying yes to some made-up question
static void release_drag(void)
{
    building_construction_order order;
    if (building_construction_release(&order)) {
        order.confirmed = next_input(BUILDING_CONSTRUCTION_ASK_MAX);
        game_command_issue_build(&order);
        builds++;
    }
}

// Starts a drag somewhere on the map, moves it, and now and then lets go or gives it up
static void move_random_drag(void)
{
    if (building_construction_in_progress() && next_input(8)) {
        int x = drag_x + next_input(5) - 2;
        int y = drag_y + next_input(5) - 2;
        if (map_grid_is_inside(x, y, 1)) {
            drag_x = x;
            drag_y = y;
            building_construction_update(x, y, map_grid_offset(x, y));
        }
        return;
    }
    if (building_construction_in_progress()) {
        if (next_input(2)) {
            release_drag();
        } else {
            building_construction_cancel();
        }
        return;
    }
    // half the drags start next to a building, where there is something to get in the way
    building *b = building_get(next_input(building_count() > 1 ? building_count() : 1));
    int x = next_input(GRID_SIZE);
    int y = next_input(GRID_SIZE);
    if (b->state == BUILDING_STATE_IN_USE && next_input(2)) {
        x = b->x + next_input(DRAG_LENGTH) - DRAG_LENGTH / 2;
        y = b->y + next_input(DRAG_LENGTH) - DRAG_LENGTH / 2;
    }
    if (!map_grid_is_inside(x, y, 1)) {
        return;
    }
    if (tame && city_finance_treasury() < TAME_FUNDS) {
        return;
    }
    building_type tool = tame ?
        TAME_DRAG_TOOLS[next_input(sizeof(TAME_DRAG_TOOLS) / sizeof(TAME_DRAG_TOOLS[0]))] :
        DRAG_TOOLS[next_input(sizeof(DRAG_TOOLS) / sizeof(DRAG_TOOLS[0]))];
    building_construction_set_type(tool, 0);
    building_construction_start(x, y, map_grid_offset(x, y));
    drag_x = x;
    drag_y = y;
    drags += building_construction_in_progress();
}

static void wait_a_moment(void)
{
    time_millis start = system_get_ticks();
    while (system_get_ticks() - start < 1) {}
}

static unsigned int cursors_seen; // frames in which the other player's cursor could be seen

static int pinned_view = -1; // the side this player looks from; -1: no rule forced and no pinning

static void frame(int number)
{
    time_set_millis(system_get_ticks());
    // each player looks from a side of their own, whatever the city was saved with
    while (pinned_view >= 0 && city_view_is_own() && city_view_orientation() != pinned_view) {
        game_orientation_rotate_left();
    }
    if (orientation != city_view_orientation()) {
        orientation = city_view_orientation();
        turns++;
        turns_in_drag += building_construction_in_progress();
    }
    int playing = (coop_get_status() == COOP_PLAYING || coop_is_recording()) && !checking_builds &&
        coop_split_replay_status() == COOP_SPLIT_NONE;
    if (playing && number % FRAMES_PER_COMMAND == 0) {
        issue_random_command();
    }
    if (playing && number % FRAMES_PER_DRAG_MOVE == 0) {
        move_random_drag();
    }
    if (coop_get_status() == COOP_PLAYING && !checking_builds) {
        // a mouse moving over the map, which the other end must hear of and never show off the map
        coop_share_cursor(map_grid_offset(10 + number / 4 % 20, 10));
        cursors_seen += coop_other_cursor() != 0;
    }
    if (number % FRAMES_PER_DRAW == 0) {
        game_animation_update();
        window_draw(0);
        platform_renderer_render(); // unshown drawing piles up in the renderer
    }
}

static void print_city(void)
{
    int standing = 0;
    for (int i = 1; i < building_count(); i++) {
        standing += building_get(i)->state == BUILDING_STATE_IN_USE;
    }
    printf("coop: city at step %u: year %d month %d, population %d, treasury %d, buildings %d%s\n",
        coop_step_count(), game_time_year(), game_time_month(), city_population(),
        city_finance_treasury(), standing, city_victory_holds_city() ? ", standing still" : "");
    fflush(stdout);
}

// How the city is doing, and a won city is governed on, as it would stand still otherwise
static void tend_tame_city(void)
{
    static unsigned int next_report;
    if (coop_get_status() != COOP_PLAYING) {
        return;
    }
    if (city_victory_awaits_decision()) {
        game_command_issue(GAME_COMMAND_CONTINUE_GOVERNING, TAME_GOVERN_MONTHS, 0);
    }
    // a city sent anew counts its steps from the start
    if (coop_step_count() + TAME_REPORT_STEPS < next_report) {
        next_report = 0;
    }
    if (coop_step_count() >= next_report) {
        print_city();
        next_report += TAME_REPORT_STEPS;
    }
}

// Goes through what a host can do with time before anyone has joined, and leaves it stopped
static int check_time_held(void)
{
    coop_set_wait_for_guest(1);
    // time stops on the map, and the tick counted for that frame is not run
    int ok = coop_run(1) && game_state_is_paused();
    // the host starts time by hand, and it stays started
    game_command_issue_toggle_pause();
    coop_run(0);
    ok &= !game_state_is_paused();
    // chosen anew, it stops time again, and taking the choice back starts it
    coop_set_wait_for_guest(0);
    coop_set_wait_for_guest(1);
    coop_run(0);
    ok &= game_state_is_paused();
    coop_set_wait_for_guest(0);
    ok &= !game_state_is_paused();
    coop_set_wait_for_guest(1);
    coop_run(0);
    return ok && game_state_is_paused() && coop_can_wait_for_guest();
}

// Once a guest has been there, the choice no longer stops anything
static int check_time_not_held_again(void)
{
    if (game_state_is_paused()) {
        game_command_issue_toggle_pause();
    }
    coop_set_wait_for_guest(1);
    coop_run(0);
    return !game_state_is_paused() && !coop_can_wait_for_guest();
}

// Whether a name is what the rest of the game may take it to be
static int is_clean_name(const uint8_t *name)
{
    int length = 0;
    while (length < COOP_NAME_LENGTH && name[length]) {
        length++;
    }
    if (length == COOP_NAME_LENGTH || (length && (name[0] == ' ' || name[length - 1] == ' '))) {
        return 0;
    }
    int num_bytes;
    for (int i = 0; i < length; i += num_bytes) {
        num_bytes = 1;
        if (name[i] != ' ' && (name[i] < ' ' ||
            font_letter_id(font_definition_for(FONT_NORMAL_BLACK), &name[i], &num_bytes) < 0 ||
            i + num_bytes > length)) {
            return 0;
        }
    }
    return 1;
}

static int name_reads_as(const char *input, const char *expected)
{
    char wire[COOP_NAME_WIRE_SIZE] = { 0 };
    snprintf(wire, sizeof(wire), "%s", input);
    uint8_t name[COOP_NAME_LENGTH];
    coop_name_read(name, wire);
    char written[COOP_NAME_WIRE_SIZE];
    coop_name_write(written, name);
    return is_clean_name(name) && strcmp(written, expected) == 0;
}

// Names that the other player could send, and what is made of them. Expects a language with a Latin font.
static int check_names_read(void)
{
    int ok = name_reads_as("Livia", "Livia") &&
        name_reads_as("L\xc3\xad" "via", "L\xc3\xad" "via") &&
        name_reads_as("  two  words  ", "two  words") &&
        name_reads_as("a\tb\n\x01" "c$@d\x7f", "abcd") &&
        name_reads_as("\xff\x80x\xc3", "x") &&
        name_reads_as("\xf0\x9f\x98\x80y\xe2\x82", "y") &&
        name_reads_as("\xcc\x81z", "z") &&
        name_reads_as("a\xe4\xb8\xad b", "a b") &&
        name_reads_as("   ", "") &&
        name_reads_as("", "");
    // no terminator
    char wire[COOP_NAME_WIRE_SIZE];
    uint8_t name[COOP_NAME_LENGTH];
    memset(wire, 'W', sizeof(wire));
    coop_name_read(name, wire);
    ok &= is_clean_name(name) && string_length(name) == COOP_NAME_LENGTH - 1;
    // the longest and widest name still leaves a message that fits over the city
    const uint8_t *text = coop_name_text(TR_COOP_NAMED_HOST_LOST, TR_COOP_HOST_LOST, name, 440);
    ok &= text_get_width(text, FONT_NORMAL_BLACK) <= 440 && string_length(text) < 100 &&
        !strstr((const char *) text, "<name>");
    ok &= coop_name_text(TR_COOP_NAMED_JOINED, TR_COOP_GUEST_JOINED, (const uint8_t *) "", 440) ==
        translation_for(TR_COOP_GUEST_JOINED);
    // anything at all, from a generator of its own so that the made-up input stays as it was
    unsigned int random = 1;
    for (int i = 0; i < RANDOM_NAMES && ok; i++) {
        for (int byte = 0; byte < COOP_NAME_WIRE_SIZE; byte++) {
            random = random * 1103515245u + 12345u;
            wire[byte] = (char) (random >> 16);
        }
        coop_name_read(name, wire);
        ok &= is_clean_name(name);
    }
    return ok;
}

// With no name chosen for co-op, the player name setting counts
static int check_own_name(void)
{
    uint8_t before[COOP_NAME_LENGTH];
    string_copy(setting_player_name(), before, COOP_NAME_LENGTH);
    setting_set_player_name(string_from_ascii("Setting"));
    uint8_t name[COOP_NAME_LENGTH];
    coop_name_set_own(string_from_ascii(""));
    coop_name_get_own(name);
    int ok = strcmp((const char *) name, "Setting") == 0;
    coop_name_set_own(string_from_ascii(" Chosen "));
    coop_name_get_own(name);
    ok &= strcmp((const char *) name, "Chosen") == 0;
    setting_set_player_name(before);
    return ok;
}

// Whether the other player's name is the one that side of this check goes by
static int other_is_named(const char *expected)
{
    return strcmp((const char *) coop_other_name(), expected) == 0;
}

// Sends the steps up to the one the guest leaves at all at once and then hangs, as a busy computer
// might: the guest is back before the host has read all it said before leaving.
static void lag_while_guest_rejoins(void)
{
    for (int i = 0; i < LAG_STEPS; i++) {
        time_set_millis(system_get_ticks());
        coop_run(1);
    }
    time_millis start = system_get_ticks();
    while (system_get_ticks() - start < LAG_MILLIS) {}
}

static int load_host_city(const headless_coop_options *options, const char *campaign)
{
    if (game_file_load_saved_game(options->save_file) != FILE_LOAD_SUCCESS) {
        fprintf(stderr, "coop: unable to load %s\n", options->save_file);
        return 0;
    }
    if (campaign && !game_campaign_load(campaign)) {
        fprintf(stderr, "coop: unable to load the campaign %s\n", campaign);
        return 0;
    }
    window_city_show();
    return 1;
}

// Waits until the play server has given a code, and writes it where the guest's side can find it
static int write_code(const headless_coop_options *options)
{
    time_millis start = system_get_ticks();
    net_way way;
    while (!coop_hosting_code(&way)) {
        net_listener_status status;
        if (!coop_hosting_online(&status) || status.state == NET_CLOSED ||
            system_get_ticks() - start > CODE_WAIT_MILLIS) {
            fprintf(stderr, "coop: no code from the play server\n");
            return 0;
        }
        time_set_millis(system_get_ticks());
        coop_run(0);
        wait_a_moment();
    }
    if (!options->code_file) {
        return 1;
    }
    FILE *fp = file_open(options->code_file, "wt");
    if (!fp) {
        fprintf(stderr, "coop: unable to write the code\n");
        return 0;
    }
    fprintf(fp, "%s\n", way.text);
    file_close(fp);
    return 1;
}

static int start_hosting(const headless_coop_options *options)
{
    return coop_host(options->host_address) && (!options->online || coop_host_online());
}

static int start_joining(const headless_coop_options *options)
{
    return options->join_code ? coop_join_code(options->join_code) : coop_join(options->join_address);
}

static int run_host(const headless_coop_options *options)
{
    // as from the menu: the host waits for the guest first, then loads a game
    if (options->saves && !start_hosting(options)) {
        return 2;
    }
    if (!load_host_city(options, options->campaign)) {
        return 2;
    }
    if (options->saves) {
        game_headless_coop_saves_print("loaded");
    }
    for (int i = 0; i < options->solo_ticks; i++) {
        time_set_millis(system_get_ticks());
        coop_run(0);
        game_command_issue(GAME_COMMAND_REFRESH_CITY_FIGURES, 0, 0);
        game_tick_run();
    }
    if (options->builds) {
        game_headless_coop_builds_prepare();
    }
    coop_set_hash_interval(options->hash_interval);
    if (!options->saves && !start_hosting(options)) {
        return 2;
    }
    int held = !options->wait || check_time_held();
    int started = 0; // whether time ran as soon as the guest had the city
    int free_after = 0; // whether time went on once the guest was gone
    int named = check_names_read() && check_own_name();
    coop_name_set_own(string_from_ascii(HOST_NAME));
    if (options->online && !write_code(options)) {
        return 2;
    }
    printf("coop: waiting\n");
    fflush(stdout);
    int joined = 0;
    int left = 0;
    int replaced = 0;
    int reloading = 0;
    int lagged = 0;
    unsigned int last_step = 0;
    time_millis last_progress = system_get_ticks();
    for (int number = 0; coop_step_count() < (unsigned int) options->steps || !joined ||
        (options->rejoin_step && !left) || (options->new_city_step && !replaced) ||
        (options->builds && !left); number++) {
        frame(number);
        if (tame) {
            tend_tame_city();
        }
        if (options->new_city_step && !replaced && coop_get_status() == COOP_PLAYING &&
            coop_step_count() >= (unsigned int) options->new_city_step) {
            if (!load_host_city(options, options->new_campaign ? options->new_campaign : options->campaign)) {
                break;
            }
            replaced = 1;
            reloading = 1;
        }
        if (options->rejoin_step > LAG_STEPS && !lagged && coop_get_status() == COOP_PLAYING &&
            coop_step_count() + LAG_STEPS >= (unsigned int) options->rejoin_step &&
            // not while the forced difference still waits to be found
            (!options->desync_step || coop_repair_count())) {
            lag_while_guest_rejoins();
            lagged = 1;
        }
        if (coop_get_status() != COOP_PLAYING && !window_is(WINDOW_CITY)) {
            // the city is only sent from the map, so close whatever popped up
            window_city_show();
        }
        // The build check waits for an answer to each command, which comes after the steps the guest
        // is behind with. Time waits for the guest, or a slow machine would take all day.
        int ticks = !options->builds || coop_get_status() != COOP_PLAYING ||
            coop_step_count() < (coop_matched_count() + 2) * options->hash_interval;
        if (!coop_run(ticks)) {
            // alone again, the city goes on
            // as in the game, it waits while this player drags
            if (joined && !building_construction_in_progress()) {
                game_tick_run();
            }
            wait_a_moment();
        }
        coop_status status = coop_get_status();
        if (options->wait && !started && status == COOP_PLAYING) {
            started = game_state_is_paused() ? -1 : 1;
        }
        joined |= status == COOP_PLAYING;
        if (status == COOP_PLAYING) {
            named &= other_is_named(GUEST_NAME);
        } else if (!coop_is_connected()) {
            named &= other_is_named("");
        }
        // the host also waits while the guest loads the city that replaced the shared one
        reloading &= status != COOP_PLAYING;
        left |= joined && !reloading && status == COOP_WAITING;
        if (options->wait && left && !free_after && !coop_is_connected()) {
            free_after = check_time_not_held_again() ? 1 : -1;
        }
        if (coop_states_differ() || (left && !options->rejoin_step && !options->reconnect)) {
            break;
        }
        if (coop_step_count() != last_step) {
            last_step = coop_step_count();
            last_progress = system_get_ticks();
        } else {
            wait_a_moment();
            if (system_get_ticks() - last_progress > IDLE_LIMIT_MILLIS) {
                break;
            }
        }
    }
    // wait for the guest's reports on the steps run so far; commands it still sends add further steps
    unsigned int reports = coop_step_count() / options->hash_interval;
    time_millis start = system_get_ticks();
    while (coop_get_status() == COOP_PLAYING && coop_matched_count() < reports &&
        system_get_ticks() - start < IDLE_LIMIT_MILLIS) {
        time_set_millis(system_get_ticks());
        coop_run(0);
        wait_a_moment();
    }
    int waited = 1;
    if (options->wait) {
        // time going on without the guest can only be seen if it left during the run
        waited = held && started == 1 && free_after >= 0 && (!options->rejoin_step || free_after == 1);
        printf("coop: time %s\n", waited ? "waited for the guest" : "DID NOT WAIT for the guest as chosen");
    }
    printf("coop: names %s\n", named ? "exchanged" : "NOT HANDLED as expected");
    printf("coop: the guest's cursor was seen %u times\n", cursors_seen);
    // saved while still shared, to be resumed by another run
    int saved = !options->saves ||
        (coop_get_status() == COOP_PLAYING && game_headless_coop_saves_write(HOST_SAVE));
    unsigned int expected = (unsigned int) options->steps / options->hash_interval;
    int ok = saved && waited && named && (cursors_seen || !joined || checking_builds) && !coop_states_differ() && coop_step_count() >= (unsigned int) options->steps &&
        coop_matched_count() >= expected && (!options->rejoin_step || left) &&
        (!options->new_city_step || replaced) && (!options->builds || (left && coop_matched_count())) &&
        // a repair nobody asked for means the cities drifted apart by themselves
        coop_repair_count() == (options->desync_step ? 1u : 0u);
    printf("coop: host ran %u steps, %u drags, %u builds and %u turns (%u in a drag), "
        "%u comparisons matched, %u repairs, %s\n",
        coop_step_count(), drags, builds, turns, turns_in_drag, coop_matched_count(), coop_repair_count(),
        ok ? "states match" :
        coop_states_differ() || coop_repair_count() > (options->desync_step ? 1u : 0u) ? "STATES DIFFER" :
        "BROKE OFF");
    coop_close();
    return ok ? 0 : 1;
}

// The two players of a real game rarely have the same settings; the host's must win
static void change_own_rules(void)
{
    setting_increase_difficulty();
    setting_toggle_gods_enabled();
    config_set(CONFIG_GP_CH_ALL_HOUSES_MERGE, !config_get(CONFIG_GP_CH_ALL_HOUSES_MERGE));
    config_set(CONFIG_GP_CH_GLOBAL_LABOUR, !config_get(CONFIG_GP_CH_GLOBAL_LABOUR));
    config_set(CONFIG_GP_CH_FIXED_WORKERS, !config_get(CONFIG_GP_CH_FIXED_WORKERS));
    config_set(CONFIG_UI_PAVED_ROADS_NEAR_GRANNARIES, !config_get(CONFIG_UI_PAVED_ROADS_NEAR_GRANNARIES));
    config_set(CONFIG_GP_CH_DEFAULT_GAME_SPEED, !config_get(CONFIG_GP_CH_DEFAULT_GAME_SPEED));
}

#define OWN_VIEW_SIZE (32 + 12 + 4 + 4)

static void read_own_view(uint8_t *view)
{
    buffer buf;
    buffer_init(&buf, view, OWN_VIEW_SIZE);
    map_bookmark_save_state(&buf);
    empire_save_state(&buf);
    buffer_write_i32(&buf, city_population_graph_order());
    buffer_write_i32(&buf, city_view_orientation());
}

// Bookmarks, empire map, graph and side looked from that the host does not have
static void change_own_view(uint8_t *view)
{
    buffer buf;
    buffer_init(&buf, view, OWN_VIEW_SIZE);
    for (int i = 0; i < 11; i++) {
        buffer_write_i32(&buf, 20 + i);
    }
    buffer_reset(&buf);
    map_bookmark_load_state(&buf);
    empire_load_state(&buf);
    city_population_set_graph_order(!city_population_graph_order());
    if (city_view_is_own()) {
        game_orientation_rotate_left();
    }
    read_own_view(view);
}

static int run_guest(const headless_coop_options *options)
{
    change_own_rules();
    config_set(CONFIG_COOP_ACCEPT_FILES, !options->no_files);
    if (options->saves) {
        game_headless_coop_saves_note_own();
    }
    coop_name_set_own(string_from_ascii(GUEST_NAME));
    int named = 1;
    if (!start_joining(options)) {
        return 2;
    }
    int joined = 0;
    int desynced = 0;
    int repaired = 0;
    int view_lost = 0;
    uint8_t own_view[OWN_VIEW_SIZE];
    int rejoined = 0;
    int saved = 0;
    unsigned int last_step = 0;
    time_millis last_progress = system_get_ticks();
    int reconnections = 0;
    for (int number = 0; coop_get_status() != COOP_OFF; number++) {
        frame(number);
        if (joined && number % FRAMES_PER_DRAW == FRAMES_PER_DRAW / 2) {
            city_view_scroll(next_input(400) - 200, next_input(400) - 200);
        }
        coop_run(0);
        joined |= coop_get_status() == COOP_PLAYING;
        if (coop_get_status() == COOP_PLAYING) {
            named &= other_is_named(HOST_NAME);
        }
        net_link_status connection;
        if (options->reconnect && coop_get_status() == COOP_OFF && coop_lost_city() &&
            coop_connection(&connection) && connection.end == NET_END_SILENT) {
            // as a player pressing "Join again" a moment later
            time_millis left = system_get_ticks();
            while (system_get_ticks() - left < REJOIN_DELAY_MILLIS) {}
            if (coop_rejoin()) {
                reconnections++;
                last_progress = system_get_ticks();
            }
        }
        if (checking_builds && coop_get_status() == COOP_PLAYING && game_headless_coop_builds_frame()) {
            break;
        }
        // the guest may keep the city too, here half way through
        if (options->saves && !saved && coop_get_status() == COOP_PLAYING &&
            coop_step_count() >= (unsigned int) options->steps / 2) {
            saved = game_headless_coop_saves_write(GUEST_SAVE) ? 1 : -1;
        }
        if (options->desync_step && !desynced && coop_step_count() >= (unsigned int) options->desync_step) {
            // a tick the host knows nothing about
            building_construction_lift_preview();
            game_tick_run();
            building_construction_redraw_preview();
            change_own_view(own_view);
            desynced = 1;
        }
        // the repaired city starts counting its steps again
        if (desynced && !repaired && coop_step_count() < (unsigned int) options->desync_step) {
            uint8_t view[OWN_VIEW_SIZE];
            read_own_view(view);
            view_lost = memcmp(view, own_view, OWN_VIEW_SIZE) != 0;
            repaired = 1;
        }
        if (options->rejoin_step && !rejoined && coop_step_count() >= (unsigned int) options->rejoin_step) {
            coop_close();
            time_millis left = system_get_ticks();
            while (system_get_ticks() - left < REJOIN_DELAY_MILLIS) {}
            // a code stays good while the host waits
            if (!start_joining(options)) {
                break;
            }
            rejoined = 1;
        }
        if (coop_step_count() != last_step) {
            last_step = coop_step_count();
            last_progress = system_get_ticks();
        } else {
            wait_a_moment();
            if (system_get_ticks() - last_progress > IDLE_LIMIT_MILLIS) {
                break;
            }
        }
    }
    // a computer too busy to run the game for half a minute loses the connection like any other
    if (coop_end_reason()) {
        printf("coop: the connection ended: %s\n", coop_end_reason());
    }
    if (options->reconnect) {
        printf("coop: joined again %d times\n", reconnections);
    }
    printf("coop: guest %s after %u steps, %u drags, %u builds and %u turns (%u in a drag)\n",
        joined ? "left" : "never joined", coop_step_count(), drags, builds, turns, turns_in_drag);
    coop_close();
    if (!named) {
        printf("coop: the guest was not told the host's name\n");
        return 1;
    }
    printf("coop: the host's cursor was seen %u times\n", cursors_seen);
    if (joined && !cursors_seen && !checking_builds) {
        return 1;
    }
    if (view_lost) {
        printf("coop: the repair replaced the guest's own bookmarks, empire map, graph or side\n");
        return 1;
    }
    if (joined && checking_builds) {
        return game_headless_coop_builds_report();
    }
    if (joined && options->saves && (saved != 1 || !game_headless_coop_saves_check_own())) {
        return 1;
    }
    return joined ? 0 : 2;
}

static int run_record(const headless_coop_options *options)
{
    coop_set_hash_interval(options->hash_interval);
    // as from the menu: recording starts first, then the player loads a game
    if (!coop_record(options->record_file)) {
        return 2;
    }
    if (game_file_load_saved_game(options->save_file) != FILE_LOAD_SUCCESS) {
        fprintf(stderr, "coop: unable to load %s\n", options->save_file);
        return 2;
    }
    window_city_show();
    coop_run(0);
    unsigned int steps = 0; // in the cities left behind
    unsigned int cities = 1;
    int replaced = 0;
    int desynced = 0;
    unsigned int last_step = 0;
    time_millis last_progress = system_get_ticks();
    for (int number = 0; coop_is_recording() && (coop_step_count() < (unsigned int) options->steps ||
        (options->new_city_step && !replaced)); number++) {
        frame(number);
        if (tame) {
            tend_tame_city();
        }
        if (number % FRAMES_PER_DRAW == FRAMES_PER_DRAW / 2) {
            city_view_scroll(next_input(400) - 200, next_input(400) - 200);
        }
        if (options->new_city_step && !replaced &&
            coop_step_count() >= (unsigned int) options->new_city_step) {
            steps += coop_step_count();
            if (game_file_load_saved_game(options->save_file) != FILE_LOAD_SUCCESS) {
                break;
            }
            cities++;
            replaced = 1;
        }
        if (options->desync_step && !desynced && coop_step_count() >= (unsigned int) options->desync_step) {
            // a tick the recording knows nothing about
            building_construction_lift_preview();
            game_tick_run();
            building_construction_redraw_preview();
            desynced = 1;
        }
        if (!window_is(WINDOW_CITY)) {
            // time only passes on the map, so close whatever popped up
            window_city_show();
        }
        coop_run(1);
        if (coop_step_count() != last_step) {
            last_step = coop_step_count();
            last_progress = system_get_ticks();
        } else if (system_get_ticks() - last_progress > IDLE_LIMIT_MILLIS) {
            break;
        }
    }
    steps += coop_step_count();
    int finished = coop_is_recording() && coop_step_count() >= (unsigned int) options->steps;
    coop_close();
    int ok = finished && !coop_recording_problem();
    printf("coop: recorded %u steps in %u cities, %u drags, %u builds and %u turns (%u in a drag), %s\n",
        steps, cities, drags, builds, turns, turns_in_drag, ok ? "saved" : "BROKE OFF");
    if (coop_recording_problem()) {
        printf("coop: the recording stopped: %s\n", coop_recording_problem());
    }
    return ok ? 0 : 1;
}

static int run_replay(const headless_coop_options *options)
{
    change_own_rules(); // the recorded rules must win
    if (!coop_replay_start(options->replay_file)) {
        printf("coop: unable to replay: %s\n", coop_recording_problem());
        return 2;
    }
    coop_replay_status status = COOP_REPLAY_GOING;
    for (int number = 1; status == COOP_REPLAY_GOING; number++) {
        time_set_millis(system_get_ticks());
        status = coop_replay_next();
        if (number % FRAMES_PER_DRAW == 0) {
            game_animation_update();
            window_draw(0);
            platform_renderer_render();
        }
    }
    static const char *OUTCOMES[] = {
        0, "reached the end", "CUT SHORT", "STATES DIFFER", "BROKEN RECORDING"
    };
    const coop_replay_totals *totals = coop_replay_progress();
    printf("coop: replayed %u steps in %u cities, %u comparisons matched, %s\n",
        totals->steps, totals->cities, totals->checks, OUTCOMES[status]);
    coop_close();
    return status == COOP_REPLAY_DONE && totals->checks ? 0 : 1;
}

// Either side of a recording played between two, which needs no city of its own
static int run_split(const headless_coop_options *options)
{
    int is_host = options->host_address != 0;
    change_own_rules(); // the recorded rules must win
    if (is_host ? !start_hosting(options) : !start_joining(options)) {
        return 2;
    }
    if (!coop_split_replay_start(options->split_file, options->realistic, options->hurry)) {
        const char *problem = coop_recording_problem();
        printf("coop: unable to play the recording: %s\n", problem ? problem : coop_end_reason());
        return 2;
    }
    if (is_host) {
        if (options->online && !write_code(options)) {
            return 2;
        }
        printf("coop: waiting\n");
        fflush(stdout);
    }
    int desynced = 0;
    unsigned int last_step = 0;
    time_millis last_progress = system_get_ticks();
    for (int number = 0; coop_split_replay_status() == COOP_SPLIT_GOING; number++) {
        frame(number);
        if (!is_host && number % FRAMES_PER_DRAW == FRAMES_PER_DRAW / 2) {
            city_view_scroll(next_input(400) - 200, next_input(400) - 200);
        }
        if (is_host && coop_get_status() == COOP_REPAIRING && !window_is(WINDOW_CITY)) {
            window_city_show();
        }
        // the host's timer: a tick a frame, unless time is stopped
        coop_run(game_state_is_paused() ? 0 : 1);
        if (!is_host && options->desync_step && !desynced &&
            coop_step_count() >= (unsigned int) options->desync_step) {
            // a tick the host knows nothing about
            building_construction_lift_preview();
            game_tick_run();
            building_construction_redraw_preview();
            desynced = 1;
        }
        if (coop_step_count() != last_step) {
            last_step = coop_step_count();
            last_progress = system_get_ticks();
        } else {
            wait_a_moment();
            if (system_get_ticks() - last_progress > IDLE_LIMIT_MILLIS) {
                break;
            }
        }
    }
    coop_split_status status = coop_split_replay_status();
    const coop_split_totals *totals = coop_split_replay_progress();
    if (status == COOP_SPLIT_DONE) {
        print_city();
        printf("coop: final state %016" PRIx64 "\n", totals->hash);
    } else if (coop_end_reason()) {
        printf("coop: the connection ended: %s\n", coop_end_reason());
    }
    printf("coop: split replay %s %s%s: %u cities, %u of %u commands given here, "
        "%u comparisons with the recording and %u between the players matched, %u repairs\n",
        is_host ? "host" : "guest",
        status == COOP_SPLIT_DONE ? "reached the end" :
        status == COOP_SPLIT_FAILED ? "FAILED" : "BROKE OFF",
        totals->cut_short ? " of a recording cut short" : "",
        totals->cities, totals->given, totals->commands, totals->checks, totals->matched,
        coop_repair_count());
    fflush(stdout);
    // the guest leaves once it has heard that the replay is over
    time_millis start = system_get_ticks();
    while (is_host && status == COOP_SPLIT_DONE && coop_is_connected() &&
        system_get_ticks() - start < IDLE_LIMIT_MILLIS) {
        time_set_millis(system_get_ticks());
        coop_run(0);
        wait_a_moment();
    }
    int ok = status == COOP_SPLIT_DONE && !coop_states_differ() &&
        (!is_host || options->realistic || totals->checks) && (!is_host || !coop_repair_count());
    coop_close();
    return ok ? 0 : 1;
}

int game_headless_coop_run(const headless_coop_options *options)
{
    input_seed = options->seed;
    checking_builds = options->builds;
    tame = options->tame;
    pinned_view = options->host_address || options->guest_view < 0 ? options->view : options->guest_view;
    if (pinned_view >= 0) {
        game_rules_force_own_view(1);
    }
    // both sides may share one user directory, except when checking saves, which also wants autosaves
    if (setting_monthly_autosave() != options->saves) {
        setting_toggle_monthly_autosave();
    }
    config_set(CONFIG_GP_CH_YEARLY_AUTOSAVE, options->saves);
    int result = options->split_file ? run_split(options) :
        options->record_file ? run_record(options) :
        options->replay_file ? run_replay(options) :
        options->host_address ? run_host(options) : run_guest(options);
    fflush(stdout);
    return result;
}
