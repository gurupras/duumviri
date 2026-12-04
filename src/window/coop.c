#include "coop.h"

#include "core/config.h"
#include "core/encoding.h"
#include "core/file.h"
#include "core/image_group.h"
#include "core/string.h"
#include "game/system.h"
#include "graphics/button.h"
#include "graphics/generic_button.h"
#include "graphics/graphics.h"
#include "graphics/image.h"
#include "graphics/panel.h"
#include "graphics/text.h"
#include "graphics/window.h"
#include "input/input.h"
#include "net/coop.h"
#include "net/coop_name.h"
#include "net/net_settings.h"
#include "translation/translation.h"
#include "widget/input_box.h"
#include "window/main_menu.h"
#include "window/text_input.h"

#include <stdio.h>
#include <string.h>

#define ADDRESS_CHARS "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:_"
#define CODE_TYPED_CHARS "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789- "
#define CODE_LENGTH 7
#define CODE_ROOM_LENGTH 3 // what is shown before the dash
#define CODE_TYPED_SIZE 12 // with room for the dash and spaces some will type
#define MAX_SHOWN_BUTTONS 12
#define FIELD_ROW_HEIGHT 44
#define MAX_WAYS_SHOWN 4
#define SHOW_SECONDS_AFTER_MILLIS 2000

static void button_name(const generic_button *button);
static void button_host(const generic_button *button);
static void button_code(const generic_button *button);
static void button_settings(const generic_button *button);
static void button_by_address(const generic_button *button);
static void button_address(const generic_button *button);
static void button_join(const generic_button *button);
static void button_accept_files(const generic_button *button);
static void button_record(const generic_button *button);
static void button_choose_city(const generic_button *button);
static void button_return(const generic_button *button);
static void button_new_code(const generic_button *button);
static void button_set_up(const generic_button *button);
static void button_wait(const generic_button *button);
static void button_stop(const generic_button *button);
static void button_back(const generic_button *button);
static void button_page_back(const generic_button *button);
static void button_server(const generic_button *button);
static void button_continue(const generic_button *button);
static void button_join_code(const generic_button *button);
static void button_transport(const generic_button *button);
static void button_field(const generic_button *button);
static void button_rejoin(const generic_button *button);
static void button_type_code(const generic_button *button);
static void button_details(const generic_button *button);
static void button_leave(const generic_button *button);

// one set for each thing the player can be doing
static const generic_button start_buttons[] = {
    {192, 80, 256, 25, button_name, 0, TR_COOP_SET_NAME},
    {192, 112, 256, 25, button_host, 0, TR_COOP_HOST},
    {192, 144, 256, 25, button_code, 0, TR_COOP_JOIN_WITH_CODE},
    {144, 173, 352, 26, button_accept_files, 0, TR_COOP_ACCEPT_FILES},
    {192, 204, 256, 25, button_record, 0, TR_COOP_RECORD},
    {192, 236, 256, 25, button_settings, 0, TR_COOP_NETWORK_SETTINGS},
    {192, 268, 256, 25, button_by_address, 0, TR_COOP_JOIN_BY_ADDRESS},
    {192, 378, 256, 25, button_back, 0, TR_COOP_BACK},
};

static const generic_button address_buttons[] = {
    {192, 164, 256, 25, button_address, 0, TR_COOP_ADDRESS_HINT},
    {192, 204, 256, 25, button_join, 0, TR_COOP_JOIN},
    {192, 378, 256, 25, button_page_back, 0, TR_COOP_BACK},
};

static const generic_button server_buttons[] = {
    {192, 150, 256, 25, button_server, 0, TR_COOP_NOT_SET},
    {192, 340, 256, 25, button_continue, 0, TR_COOP_CONTINUE},
    {192, 378, 256, 25, button_page_back, 0, TR_COOP_BACK},
};

static const generic_button code_buttons[] = {
    {192, 340, 256, 25, button_join_code, 0, TR_COOP_JOIN},
    {192, 378, 256, 25, button_page_back, 0, TR_COOP_BACK},
};

static const generic_button details_buttons[] = {
    {192, 378, 256, 25, button_page_back, 0, TR_COOP_BACK},
};

static const generic_button guest_buttons[] = {
    {192, 378, 256, 25, button_stop, 0, TR_BUTTON_CANCEL},
};

// After joining has come to nothing. The first is not there when trying again cannot help.
static const generic_button ended_buttons[] = {
    {192, 302, 256, 25, button_rejoin, 0, TR_COOP_TRY_AGAIN},
    {192, 340, 256, 25, button_details, 0, TR_COOP_DETAILS},
    {192, 378, 256, 25, button_leave, 0, TR_COOP_BACK},
};

static const generic_button lost_buttons[] = {
    {192, 340, 256, 25, button_rejoin, 0, TR_COOP_JOIN_AGAIN},
    {192, 378, 256, 25, button_leave, 0, TR_COOP_BACK},
};

static const generic_button recording_buttons[] = {
    {192, 84, 256, 25, button_choose_city, 0, TR_COOP_CHOOSE_CITY},
    {192, 378, 256, 25, button_stop, 0, TR_COOP_STOP_RECORDING},
};

typedef enum {
    PAGE_MAIN, // whatever co-op is doing
    PAGE_ADDRESS, // joining by address
    PAGE_SERVER, // asking a guest for the play server
    PAGE_CODE, // joining with a code
    PAGE_SETTINGS,
    PAGE_DETAILS // of why joining came to nothing
} coop_page;

typedef enum {
    VIEW_START,
    VIEW_ADDRESS,
    VIEW_SERVER,
    VIEW_CODE,
    VIEW_SETTINGS,
    VIEW_DETAILS,
    VIEW_RECORDING,
    VIEW_ENDED,
    VIEW_GUEST,
    VIEW_HOST
} coop_view;

static struct {
    unsigned int focus_button_id;
    translation_key error;
    int in_city; // opened over the host's city rather than from the main menu
    coop_page page;
    int settings_transport; // which one the settings page shows
    int settings_changed; // of play with a code
    int editing_field;
    uint8_t code[CODE_TYPED_SIZE];
    generic_button buttons[MAX_SHOWN_BUTTONS];
    unsigned int num_buttons;
} data;

static input_box code_input = {
    .x = 192,
    .y = 150,
    .width_blocks = 16,
    .height_blocks = 3,
    .font = FONT_NORMAL_WHITE,
    .text = data.code,
    .text_length = CODE_TYPED_SIZE,
    .allowed_chars = CODE_TYPED_CHARS
};

static void set_page(coop_page page)
{
    if (data.page == PAGE_CODE) {
        input_box_stop(&code_input);
    }
    data.page = page;
    data.focus_button_id = 0;
    data.error = 0;
    if (page == PAGE_CODE) {
        data.code[0] = 0;
        input_box_start(&code_input);
        system_keyboard_show();
    }
}

static const net_transport *online_transport(void)
{
    return net_transport_by_id("online");
}

static const net_transport *settings_transport(void)
{
    return net_transport_at(data.settings_transport);
}

static int is_server_set(void)
{
    return online_transport() && *net_settings_get(online_transport(), "server");
}

static coop_view current_view(void)
{
    switch (data.page) {
        case PAGE_ADDRESS: return VIEW_ADDRESS;
        case PAGE_SERVER: return VIEW_SERVER;
        case PAGE_CODE: return VIEW_CODE;
        case PAGE_SETTINGS: return VIEW_SETTINGS;
        case PAGE_DETAILS:
            if (coop_can_rejoin()) {
                return VIEW_DETAILS;
            }
            break;
        default:
            break;
    }
    if (coop_is_recording()) {
        return VIEW_RECORDING;
    }
    if (coop_can_rejoin()) {
        return VIEW_ENDED;
    }
    if (coop_get_status() == COOP_OFF) {
        return VIEW_START;
    }
    return coop_is_guest() ? VIEW_GUEST : VIEW_HOST;
}

static void add_button(const generic_button *button)
{
    if (data.num_buttons < MAX_SHOWN_BUTTONS) {
        data.buttons[data.num_buttons++] = *button;
    }
}

static void add_buttons(const generic_button *buttons, int count)
{
    for (int i = 0; i < count; i++) {
        add_button(&buttons[i]);
    }
}

#define ADD_ALL(buttons) add_buttons(buttons, sizeof(buttons) / sizeof(generic_button))

// Whether the way joining ended calls for typing the code once more
static int needs_another_code(net_end end)
{
    return coop_joins_by_code() && (end == NET_END_BAD_INPUT || end == NET_END_WRONG_CODE ||
        end == NET_END_CODE_USED_UP || end == NET_END_BLOCKED || end == NET_END_NO_HOST);
}

static void add_ended_buttons(void)
{
    net_link_status status;
    coop_connection(&status);
    int lost = coop_lost_city();
    if (lost && !needs_another_code(status.end)) {
        ADD_ALL(lost_buttons);
        return;
    }
    generic_button first = ended_buttons[0];
    int has_first = 1;
    if (needs_another_code(status.end)) {
        first.left_click_handler = button_type_code;
        first.parameter1 = TR_COOP_ENTER_CODE_AGAIN;
    } else if (status.end == NET_END_SERVER_UNSET) {
        first.left_click_handler = button_set_up;
        first.parameter1 = TR_COOP_NETWORK_SETTINGS;
    } else if (status.end == NET_END_BAD_INPUT) {
        has_first = 0;
    }
    if (has_first) {
        add_button(&first);
    }
    add_button(&ended_buttons[1]);
    add_button(&ended_buttons[2]);
}

// Where a host's guest can get in with a code, and what can be done about that
static void add_online_button(void)
{
    net_listener_status status;
    if (!coop_hosting_online(&status)) {
        return;
    }
    generic_button button = {240, 190, 160, 22, button_new_code, 0, TR_COOP_NEW_CODE};
    if (status.state == NET_CLOSED) {
        button.left_click_handler = button_set_up;
        button.parameter1 = TR_COOP_SET_UP;
    } else if (status.state != NET_OPEN) {
        return;
    }
    add_button(&button);
}

static void add_host_buttons(void)
{
    generic_button first = {192, 80, 256, 25, button_choose_city, 0, TR_COOP_CHOOSE_CITY};
    if (data.in_city) {
        first.left_click_handler = button_return;
        first.parameter1 = TR_COOP_RETURN_TO_CITY;
    }
    add_button(&first);
    generic_button stop = {192, 378, 256, 25, button_stop, 0, TR_COOP_STOP};
    add_button(&stop);
    if (!coop_is_connected()) {
        add_online_button();
        if (coop_can_wait_for_guest()) {
            generic_button wait = {144, 270, 352, 36, button_wait, 0, TR_COOP_WAIT_FOR_GUEST};
            add_button(&wait);
        }
    }
}

static void add_settings_buttons(void)
{
    const net_transport *transport = settings_transport();
    generic_button tabs = {192, 82, 256, 25, button_transport, 0, transport->name};
    add_button(&tabs);
    for (int i = 0; i < transport->num_fields; i++) {
        const net_field *field = &transport->fields[i];
        generic_button button = {300, 112 + i * FIELD_ROW_HEIGHT, 204, 25, button_field, 0, field->label, i};
        if (field->type == NET_FIELD_BOOL) {
            button.x = 144;
            button.width = 352;
        }
        add_button(&button);
    }
    generic_button back = {192, 378, 256, 25, button_page_back, 0, TR_COOP_BACK};
    add_button(&back);
}

static void build_buttons(coop_view view)
{
    data.num_buttons = 0;
    switch (view) {
        case VIEW_START:
            for (unsigned int i = 0; i < sizeof(start_buttons) / sizeof(generic_button); i++) {
                void (*handler)(const generic_button *) = start_buttons[i].left_click_handler;
                if (coop_has_online() || (handler != button_code && handler != button_settings)) {
                    add_button(&start_buttons[i]);
                }
            }
            break;
        case VIEW_ADDRESS: ADD_ALL(address_buttons); break;
        case VIEW_SERVER: ADD_ALL(server_buttons); break;
        case VIEW_CODE: ADD_ALL(code_buttons); break;
        case VIEW_SETTINGS: add_settings_buttons(); break;
        case VIEW_DETAILS: ADD_ALL(details_buttons); break;
        case VIEW_RECORDING:
            ADD_ALL(recording_buttons);
            if (data.in_city) {
                data.buttons[0].left_click_handler = button_return;
                data.buttons[0].parameter1 = TR_COOP_RETURN_TO_CITY;
            }
            break;
        case VIEW_ENDED: add_ended_buttons(); break;
        case VIEW_GUEST: ADD_ALL(guest_buttons); break;
        case VIEW_HOST: add_host_buttons(); break;
    }
}

static void draw_background(void)
{
    graphics_reset_dialog();
    graphics_reset_clip_rectangle();
    image_draw_fullscreen_background(image_group(GROUP_INTERMEZZO_BACKGROUND));
}

static void draw_message(translation_key message, int y)
{
    text_draw_multiline(translation_for(message), 144, y, 352, 1, FONT_NORMAL_BLACK, 0);
}

// Names the other player in the message, if they have a name
static void draw_message_about_other(translation_key named, translation_key unnamed, int y)
{
    text_draw_multiline(coop_name_text(named, unnamed, coop_other_name(), 0), 144, y, 352, 1, FONT_NORMAL_BLACK, 0);
}

static void draw_end_reason(int y)
{
    static uint8_t reason[300];
    encoding_from_utf8(coop_end_reason(), reason, sizeof(reason));
    draw_message(TR_COOP_DISCONNECTED, y);
    text_draw_multiline(reason, 144, y + 20, 352, 1, FONT_NORMAL_BLACK, 0);
}

static void draw_files_progress(translation_key message)
{
    int percent = coop_files_progress();
    if (percent >= 0) {
        text_draw_label_and_number_centered(translation_for(message), percent, "%", 112, 200, 416,
            FONT_NORMAL_BLACK, 0);
    }
}

static void draw_centered_ascii(const char *text, int y, font_t font)
{
    text_draw_centered(string_from_ascii(text), 112, y, 416, font, 0);
}

// How a guest can get in: the addresses of this computer, without the port if it is the usual one
static void draw_ways(int y, int max_shown)
{
    net_listener_status status;
    if (!coop_hosting(&status)) {
        return;
    }
    if (!status.num_ways) {
        if (status.state == NET_CLOSED) {
            draw_message(TR_COOP_NO_ADDRESS, y);
        }
        return;
    }
    text_draw_centered(translation_for(TR_COOP_OWN_ADDRESS), 112, y, 416, FONT_NORMAL_BLACK, 0);
    int shown = 0;
    for (int i = 0; i < status.num_ways && shown < max_shown; i++) {
        net_way way;
        if (!coop_hosting_way(i, &way)) {
            continue;
        }
        char *colon = strrchr(way.text, ':');
        if (way.kind == NET_WAY_ADDRESS && colon && strcmp(colon + 1, COOP_DEFAULT_PORT) == 0) {
            *colon = 0;
        }
        draw_centered_ascii(way.text, y + 18 + 18 * shown++, FONT_NORMAL_BLACK);
    }
}

// A code with room around its dash, a gap shown for each character it still lacks
static void format_code(const char *typed, char shown[16])
{
    char characters[CODE_LENGTH];
    int count = 0;
    for (; *typed && count < CODE_LENGTH; typed++) {
        if (*typed != ' ' && *typed != '-') {
            characters[count++] = *typed >= 'a' && *typed <= 'z' ? *typed - 'a' + 'A' : *typed;
        }
    }
    int length = 0;
    for (int i = 0; i < CODE_LENGTH; i++) {
        if (i == CODE_ROOM_LENGTH) {
            length += snprintf(shown + length, 16 - length, " - ");
        }
        shown[length++] = i < count ? characters[i] : '_';
        shown[length] = 0;
    }
}

static int count_code_characters(const uint8_t *typed)
{
    int count = 0;
    for (; *typed; typed++) {
        count += *typed != ' ' && *typed != '-';
    }
    return count;
}

static translation_key end_message(net_end end)
{
    switch (end) {
        case NET_END_PEER: return TR_COOP_END_PEER;
        case NET_END_SILENT: return TR_COOP_END_SILENT;
        case NET_END_BAD_INPUT: return coop_joins_by_code() ? TR_COOP_END_BAD_CODE : TR_COOP_END_BAD_INPUT;
        case NET_END_NOT_FOUND: return TR_COOP_END_NOT_FOUND;
        case NET_END_REFUSED: return TR_COOP_END_REFUSED;
        case NET_END_UNREACHABLE: return coop_joins_by_code() ? TR_COOP_END_NO_PATH : TR_COOP_END_UNREACHABLE;
        case NET_END_SERVER_UNSET: return TR_COOP_END_SERVER_UNSET;
        case NET_END_SERVER_SILENT: return TR_COOP_END_SERVER_SILENT;
        case NET_END_SERVER_REFUSED: return TR_COOP_END_SERVER_REFUSED;
        case NET_END_NO_HOST: return TR_COOP_END_NO_HOST;
        case NET_END_WRONG_CODE: return TR_COOP_END_WRONG_CODE;
        case NET_END_CODE_USED_UP: return TR_COOP_END_CODE_USED_UP;
        case NET_END_BLOCKED: return TR_COOP_END_BLOCKED;
        case NET_END_VERSION: return TR_COOP_END_VERSION;
        case NET_END_LOCAL: return TR_COOP_END_LOCAL;
        default: return 0;
    }
}

static void draw_route(int y)
{
    net_link_status status;
    if (!coop_connection(&status) || status.state != NET_OPEN || status.route == NET_ROUTE_UNKNOWN) {
        return;
    }
    translation_key route = status.route == NET_ROUTE_LOCAL ? TR_COOP_ROUTE_LOCAL :
        status.route == NET_ROUTE_DIRECT ? TR_COOP_ROUTE_DIRECT : TR_COOP_ROUTE_RELAYED;
    if (status.round_trip_millis >= 0) {
        text_draw_label_and_number_centered(translation_for(route), status.round_trip_millis, " ms",
            112, y, 416, FONT_NORMAL_BLACK, 0);
    } else {
        text_draw_centered(translation_for(route), 112, y, 416, FONT_NORMAL_BLACK, 0);
    }
}

// Joining with a code takes a few stages, shown as a list with the current one marked
static void draw_stages(const net_link_status *status)
{
    static const translation_key STAGES[] = {
        TR_COOP_STAGE_SERVER, TR_COOP_STAGE_HOST, TR_COOP_STAGE_CODE, TR_COOP_STAGE_PATH, TR_COOP_STAGE_CITY
    };
    int current = status->stage <= NET_STAGE_SERVER ? 0 : status->stage - NET_STAGE_SERVER;
    for (int i = 0; i < (int) (sizeof(STAGES) / sizeof(STAGES[0])); i++) {
        int y = 110 + 24 * i;
        font_t font = i == current ? FONT_NORMAL_BLACK : FONT_NORMAL_PLAIN;
        if (i < current) {
            text_draw(string_from_ascii("x"), 180, y, FONT_NORMAL_BLACK, 0);
        } else if (i == current) {
            text_draw(string_from_ascii(">"), 180, y, FONT_NORMAL_BLACK, 0);
        }
        text_draw(translation_for(STAGES[i]), 204, y, font, i > current ? COLOR_FONT_LIGHT_GRAY : 0);
    }
    if (status->stage_millis >= SHOW_SECONDS_AFTER_MILLIS) {
        text_draw_number_centered_postfix(status->stage_millis / 1000, "s", 112, 250, 416, FONT_NORMAL_BLACK);
    }
}

static void draw_connecting(const net_link_status *status)
{
    if (coop_joins_by_code()) {
        draw_stages(status);
        return;
    }
    static const translation_key STAGES[] = {
        [NET_STAGE_STARTING] = TR_COOP_STAGE_STARTING,
        [NET_STAGE_SERVER] = TR_COOP_STAGE_SERVER,
        [NET_STAGE_HOST] = TR_COOP_STAGE_HOST,
        [NET_STAGE_CODE] = TR_COOP_STAGE_CODE,
        [NET_STAGE_PATH] = TR_COOP_STAGE_PATH,
        [NET_STAGE_DONE] = TR_COOP_STAGE_STARTING
    };
    text_draw_centered(translation_for(STAGES[status->stage]), 112, 140, 416, FONT_NORMAL_BLACK, 0);
    if (status->stage_millis >= SHOW_SECONDS_AFTER_MILLIS) {
        text_draw_number_centered_postfix(status->stage_millis / 1000, "s", 112, 166, 416, FONT_NORMAL_BLACK);
    }
}

static void draw_guest(void)
{
    net_link_status status;
    if (coop_connection(&status) && status.state == NET_CONNECTING) {
        draw_connecting(&status);
        return;
    }
    draw_message_about_other(TR_COOP_NAMED_WAITING_FOR_CITY, TR_COOP_WAITING_FOR_CITY, 120);
    draw_files_progress(TR_COOP_RECEIVING_PROGRESS);
    draw_route(240);
}

// Joining came to nothing, or what it brought has ended
static void draw_ended(void)
{
    net_link_status status;
    coop_connection(&status);
    draw_message(coop_lost_city() ? TR_COOP_CONNECTION_LOST : TR_COOP_COULD_NOT_CONNECT, 100);
    translation_key why = end_message(status.end);
    if (why) {
        draw_message(why, 150);
    } else if (coop_end_reason()) {
        // the game ended it, and says why itself
        draw_end_reason(150);
    }
}

static void draw_details(void)
{
    net_link_status status;
    coop_connection(&status);
    draw_message(TR_COOP_COULD_NOT_CONNECT, 90);
    if (coop_end_reason()) {
        draw_end_reason(130);
    }
    if (*status.detail) {
        static uint8_t detail[NET_DETAIL_MAX * 2];
        encoding_from_utf8(status.detail, detail, sizeof(detail));
        text_draw_multiline(detail, 144, 230, 352, 1, FONT_NORMAL_BLACK, 0);
    }
}

static void draw_online(void)
{
    net_listener_status status;
    if (!coop_hosting_online(&status)) {
        return;
    }
    text_draw_centered(translation_for(TR_COOP_OVER_INTERNET), 112, 114, 416, FONT_NORMAL_BLACK, 0);
    net_way way;
    if (coop_hosting_code(&way)) {
        char shown[16];
        format_code(way.text, shown);
        text_draw_centered(translation_for(TR_COOP_TELL_CODE), 112, 136, 416, FONT_NORMAL_BLACK, 0);
        draw_centered_ascii(shown, 158, FONT_LARGE_BLACK);
    } else if (status.end == NET_END_SERVER_UNSET) {
        draw_message(TR_COOP_NEEDS_SERVER, 138);
    } else if (status.end != NET_END_NONE) {
        draw_message(end_message(status.end), 138);
    } else {
        draw_message(TR_COOP_REACHING_SERVER, 146);
    }
}

static void draw_host(void)
{
    if (coop_is_connected()) {
        draw_files_progress(TR_COOP_SENDING_PROGRESS);
        if (!data.in_city) {
            draw_message_about_other(TR_COOP_NAMED_CONNECTED, TR_COOP_GUEST_CONNECTED, 124);
        } else if (coop_guest_is_kept_out()) {
            draw_message_about_other(TR_COOP_NAMED_KEPT_OUT, TR_COOP_GUEST_KEPT_OUT, 124);
        } else {
            draw_message_about_other(TR_COOP_NAMED_IN_CITY, TR_COOP_GUEST_IN_CITY, 124);
        }
        draw_route(240);
        return;
    }
    net_listener_status status;
    if (coop_hosting_online(&status)) {
        draw_online();
        draw_ways(216, 2);
    } else {
        draw_message(TR_COOP_JOIN_NOW_OR_LATER, 124);
        draw_ways(168, MAX_WAYS_SHOWN);
    }
    // why the last one to join has gone
    if (coop_end_reason()) {
        draw_end_reason(312);
    }
}

static void draw_server_page(void)
{
    text_draw_centered(translation_for(TR_COOP_SERVER_ASK), 112, 120, 416, FONT_NORMAL_BLACK, 0);
    draw_message(TR_COOP_SERVER_ASKED_ONCE, 192);
}

static void draw_code_page(void)
{
    text_draw_centered(translation_for(TR_COOP_CODE_FROM_HOST), 112, 120, 416, FONT_NORMAL_BLACK, 0);
    inner_panel_draw(code_input.x, code_input.y, code_input.width_blocks, code_input.height_blocks);
    char shown[16];
    format_code((const char *) data.code, shown);
    text_draw_centered(string_from_ascii(shown), code_input.x, code_input.y + 14,
        code_input.width_blocks * BLOCK_SIZE, FONT_LARGE_BROWN, 0);
    if (data.error) {
        draw_message(data.error, 220);
    }
}

static void draw_settings_page(void)
{
    const net_transport *transport = settings_transport();
    for (int i = 0; i < transport->num_fields; i++) {
        const net_field *field = &transport->fields[i];
        int y = 112 + i * FIELD_ROW_HEIGHT;
        if (field->type != NET_FIELD_BOOL) {
            text_draw(translation_for(field->label), 136, y + 7, FONT_NORMAL_BLACK, 0);
        }
        if (field->flags & NET_FIELD_HOSTING) {
            text_draw_right_aligned(translation_for(TR_COOP_HOSTING_ONLY), 144, y + 28, 356,
                FONT_NORMAL_BLACK, 0);
        }
    }
    draw_message(TR_COOP_SAVED_PLAIN, 316);
}

// The name of the recording, without the folder it is in
static void draw_recording_name(int y)
{
    text_draw_centered(string_from_ascii(file_remove_path(coop_recording_path())), 112, y, 416,
        FONT_NORMAL_BLACK, 0);
}

static void draw_recording(void)
{
    draw_message(TR_COOP_RECORDING, 130);
    draw_message(TR_COOP_RECORDING_FILE, 248);
    draw_recording_name(290);
}

// What there is to know about what was last tried, if anything
static void draw_last_outcome(void)
{
    if (data.error) {
        draw_message(data.error, 300);
    } else if (coop_end_reason()) {
        draw_end_reason(300);
    } else if (coop_recording_problem()) {
        draw_message(TR_COOP_RECORDING_STOPPED, 300);
        text_draw_multiline(string_from_ascii(coop_recording_problem()), 144, 320, 352, 1, FONT_NORMAL_BLACK, 0);
    } else if (*coop_recording_path()) {
        draw_message(TR_COOP_RECORDING_FILE, 300);
        draw_recording_name(342);
    }
}

static void draw_checkbox(const generic_button *b, int checked, int focused)
{
    button_border_draw(b->x, b->y + 4, 20, 20, focused);
    if (checked) {
        text_draw(string_from_ascii("x"), b->x + 6, b->y + 7, FONT_NORMAL_BLACK, 0);
    }
    text_draw_multiline(translation_for(b->parameter1), b->x + 30, b->y + 7, b->width - 30, 0,
        FONT_NORMAL_BLACK, 0);
}

static void draw_button_label(const generic_button *b)
{
    const uint8_t *label = translation_for(b->parameter1);
    static uint8_t value[NET_TARGET_MAX];
    if (b->left_click_handler == button_address && *config_get_string(CONFIG_STRING_COOP_ADDRESS)) {
        label = string_from_ascii(config_get_string(CONFIG_STRING_COOP_ADDRESS));
    } else if (b->left_click_handler == button_name) {
        uint8_t name[COOP_NAME_LENGTH];
        coop_name_get_own(name);
        label = coop_name_text(TR_COOP_NAME, TR_COOP_SET_NAME, name, b->width - 16);
    } else if (b->left_click_handler == button_server && is_server_set()) {
        label = string_from_ascii(net_settings_get(online_transport(), "server"));
    } else if (b->left_click_handler == button_field) {
        const net_field *field = &settings_transport()->fields[b->parameter2];
        const char *current = net_settings_get(settings_transport(), field->key);
        if (!*current) {
            label = translation_for(TR_COOP_NOT_SET);
        } else if (field->type == NET_FIELD_SECRET) {
            label = string_from_ascii("********");
        } else {
            encoding_from_utf8(current, value, sizeof(value));
            label = value;
        }
    }
    text_draw_centered_ellipsized(label, b->x + 4, b->y + 7, b->width - 8, FONT_NORMAL_GREEN, 0);
}

static int is_checkbox(const generic_button *b, int *checked)
{
    if (b->left_click_handler == button_wait) {
        *checked = coop_waits_for_guest();
    } else if (b->left_click_handler == button_accept_files) {
        *checked = config_get(CONFIG_COOP_ACCEPT_FILES);
    } else if (b->left_click_handler == button_field &&
        settings_transport()->fields[b->parameter2].type == NET_FIELD_BOOL) {
        *checked = strcmp(net_settings_get(settings_transport(),
            settings_transport()->fields[b->parameter2].key), "1") == 0;
    } else {
        return 0;
    }
    return 1;
}

static void draw_foreground(void)
{
    graphics_in_dialog();
    // drawn each time, as what it says changes when the other player arrives or leaves
    outer_panel_draw(112, 32, 26, 25);
    coop_view view = current_view();
    translation_key title = view == VIEW_SETTINGS ? TR_COOP_NETWORK_SETTINGS :
        view == VIEW_ADDRESS ? TR_COOP_JOIN_BY_ADDRESS :
        view == VIEW_SERVER || view == VIEW_CODE ? TR_COOP_JOIN_WITH_CODE : TR_MAIN_MENU_COOP;
    text_draw_centered(translation_for(title), 112, 50, 416, FONT_LARGE_BLACK, 0);

    switch (view) {
        case VIEW_START: draw_last_outcome(); break;
        case VIEW_ADDRESS:
            text_draw_centered(translation_for(TR_COOP_ADDRESS), 112, 140, 416, FONT_NORMAL_BLACK, 0);
            draw_last_outcome();
            break;
        case VIEW_SERVER: draw_server_page(); break;
        case VIEW_CODE: draw_code_page(); break;
        case VIEW_SETTINGS: draw_settings_page(); break;
        case VIEW_DETAILS: draw_details(); break;
        case VIEW_RECORDING: draw_recording(); break;
        case VIEW_ENDED: draw_ended(); break;
        case VIEW_GUEST: draw_guest(); break;
        case VIEW_HOST: draw_host(); break;
    }

    build_buttons(view);
    for (unsigned int i = 0; i < data.num_buttons; i++) {
        const generic_button *b = &data.buttons[i];
        int checked;
        if (is_checkbox(b, &checked)) {
            draw_checkbox(b, checked, data.focus_button_id == i + 1);
            continue;
        }
        large_label_draw_custom_size(b->x, b->y, b->width, b->height);
        if (data.focus_button_id == i + 1) {
            graphics_shade_rect(b->x, b->y, b->width, b->height, 2);
        }
        draw_button_label(b);
    }
    graphics_reset_dialog();
}

// Leaves a page for the one it was opened from
static void leave_page(void)
{
    int restart = data.page == PAGE_SETTINGS && data.settings_changed;
    data.settings_changed = 0;
    set_page(PAGE_MAIN);
    net_listener_status status;
    // a code that is waiting was made with the settings as they were
    if (restart && coop_hosting_online(&status)) {
        coop_host_online();
    }
}

static void join_with_typed_code(void)
{
    if (count_code_characters(data.code) != CODE_LENGTH) {
        data.error = TR_COOP_CODE_INCOMPLETE;
        return;
    }
    char code[CODE_TYPED_SIZE];
    snprintf(code, sizeof(code), "%s", (const char *) data.code);
    set_page(PAGE_MAIN);
    // an attempt that fails says why on a screen of its own
    if (!coop_join_code(code) && !coop_can_rejoin()) {
        data.error = TR_COOP_JOIN_FAILED;
    }
}

static void handle_input(const mouse *m, const hotkeys *h)
{
    build_buttons(current_view());
    if (data.page == PAGE_CODE) {
        input_box_handle_mouse(mouse_in_dialog(m), &code_input);
        if (input_box_is_accepted()) {
            join_with_typed_code();
            return;
        }
    }
    if (generic_buttons_handle_mouse(mouse_in_dialog(m), 0, 0, data.buttons, data.num_buttons,
        &data.focus_button_id)) {
        return;
    }
    if (input_go_back_requested(m, h)) {
        if (data.page != PAGE_MAIN) {
            leave_page();
            return;
        }
        if (data.in_city) {
            window_go_back();
            return;
        }
        // a game being hosted keeps waiting; joining is given up
        if (coop_is_guest() || coop_can_rejoin()) {
            coop_close();
        }
        window_main_menu_show(0);
    }
}

static void set_name(const uint8_t *text)
{
    coop_name_set_own(text);
}

static void button_name(const generic_button *button)
{
    static uint8_t name[COOP_NAME_LENGTH];
    coop_name_get_own(name);
    window_text_input_show(translation_for(TR_COOP_NAME_TITLE), 0, name, COOP_NAME_LENGTH, set_name);
}

static void button_host(const generic_button *button)
{
    const net_transport *tcp = net_transport_by_id("tcp");
    const char *port = tcp ? net_settings_get(tcp, "port") : "";
    int by_address = coop_host(*port ? port : COOP_DEFAULT_PORT);
    int by_code = coop_has_online() && coop_host_online();
    data.error = by_address || by_code ? 0 : TR_COOP_HOST_FAILED;
}

static void button_code(const generic_button *button)
{
    set_page(is_server_set() ? PAGE_CODE : PAGE_SERVER);
}

static void open_settings(void)
{
    set_page(PAGE_SETTINGS);
    data.settings_changed = 0;
    data.settings_transport = 0;
    for (int i = 0; i < net_num_transports(); i++) {
        if (net_transport_at(i) == online_transport()) {
            data.settings_transport = i;
        }
    }
}

static void button_settings(const generic_button *button)
{
    open_settings();
}

static void button_by_address(const generic_button *button)
{
    set_page(PAGE_ADDRESS);
}

static void set_address(const uint8_t *text)
{
    char address[CONFIG_STRING_VALUE_MAX];
    snprintf(address, sizeof(address), "%s", (const char *) text);
    config_set_string(CONFIG_STRING_COOP_ADDRESS, address);
    data.error = 0;
}

static void button_address(const generic_button *button)
{
    // the longest address that still has room for the default port
    static uint8_t text[CONFIG_STRING_VALUE_MAX - sizeof(COOP_DEFAULT_PORT)];
    string_copy(string_from_ascii(config_get_string(CONFIG_STRING_COOP_ADDRESS)), text, sizeof(text));
    window_text_input_expanded_show(translation_for(TR_COOP_ADDRESS_HINT), string_from_ascii("192.168.1.20"),
        text, sizeof(text), set_address, ADDRESS_CHARS);
}

static void button_join(const generic_button *button)
{
    const char *typed = config_get_string(CONFIG_STRING_COOP_ADDRESS);
    char address[CONFIG_STRING_VALUE_MAX + sizeof(COOP_DEFAULT_PORT)];
    if (strchr(typed, ':')) {
        snprintf(address, sizeof(address), "%s", typed);
    } else {
        snprintf(address, sizeof(address), "%s:%s", typed, COOP_DEFAULT_PORT);
    }
    // an attempt that fails says why on a screen of its own
    if (*typed && (coop_join(address) || coop_can_rejoin())) {
        set_page(PAGE_MAIN);
    } else {
        data.error = TR_COOP_JOIN_FAILED;
    }
}

static void button_accept_files(const generic_button *button)
{
    config_set(CONFIG_COOP_ACCEPT_FILES, !config_get(CONFIG_COOP_ACCEPT_FILES));
    data.error = 0;
}

static void button_record(const generic_button *button)
{
    data.error = coop_record(0) ? 0 : TR_COOP_RECORD_FAILED;
}

static void button_choose_city(const generic_button *button)
{
    window_main_menu_show(0);
}

static void button_return(const generic_button *button)
{
    window_go_back();
}

static void button_new_code(const generic_button *button)
{
    coop_host_online();
}

static void button_set_up(const generic_button *button)
{
    // a guest gives up the attempt, whose outcome the settings page would only hide
    if (coop_can_rejoin()) {
        coop_close();
    }
    open_settings();
}

static void button_wait(const generic_button *button)
{
    coop_set_wait_for_guest(!coop_waits_for_guest());
}

static void button_stop(const generic_button *button)
{
    coop_close();
    if (data.in_city) {
        // hosting is started from the main menu, so there is nothing more to do here
        window_go_back();
    }
}

static void button_back(const generic_button *button)
{
    // over a city when what it was opened for ended by itself
    if (data.in_city) {
        window_go_back();
        return;
    }
    window_main_menu_show(0);
}

static void button_page_back(const generic_button *button)
{
    leave_page();
}

static void set_server(const uint8_t *text)
{
    char server[NET_TARGET_MAX];
    encoding_to_utf8(text, server, sizeof(server), 0);
    net_settings_set(online_transport(), "server", server);
}

static void button_server(const generic_button *button)
{
    static uint8_t text[CONFIG_STRING_VALUE_MAX];
    encoding_from_utf8(net_settings_get(online_transport(), "server"), text, sizeof(text));
    window_text_input_expanded_show(translation_for(TR_COOP_FIELD_SERVER), 0, text, sizeof(text), set_server,
        ADDRESS_CHARS);
}

static void button_continue(const generic_button *button)
{
    if (is_server_set()) {
        set_page(PAGE_CODE);
    }
}

static void button_join_code(const generic_button *button)
{
    join_with_typed_code();
}

static void button_transport(const generic_button *button)
{
    for (int i = 1; i <= net_num_transports(); i++) {
        int next = (data.settings_transport + i) % net_num_transports();
        if (net_transport_at(next)->num_fields) {
            data.settings_transport = next;
            break;
        }
    }
}

static void change_setting(const char *value)
{
    const net_transport *transport = settings_transport();
    net_settings_set(transport, transport->fields[data.editing_field].key, value);
    data.settings_changed |= transport == online_transport();
}

static void set_field(const uint8_t *text)
{
    char value[NET_TARGET_MAX];
    encoding_to_utf8(text, value, sizeof(value), 0);
    change_setting(value);
}

static void button_field(const generic_button *button)
{
    const net_transport *transport = settings_transport();
    data.editing_field = button->parameter2;
    const net_field *field = &transport->fields[data.editing_field];
    const char *current = net_settings_get(transport, field->key);
    if (field->type == NET_FIELD_BOOL) {
        change_setting(strcmp(current, "1") == 0 ? "0" : "1");
        return;
    }
    static uint8_t text[NET_TARGET_MAX];
    int size = field->max_length < NET_TARGET_MAX ? field->max_length + 1 : NET_TARGET_MAX;
    encoding_from_utf8(current, text, size);
    if (field->type == NET_FIELD_SECRET) {
        window_text_input_show(translation_for(field->label), 0, text, size, set_field);
    } else {
        window_text_input_expanded_show(translation_for(field->label), 0, text, size, set_field,
            field->type == NET_FIELD_NUMBER ? "0123456789" : ADDRESS_CHARS);
    }
}

static void button_rejoin(const generic_button *button)
{
    // whether it starts or not, the screen then shows how it stands
    coop_rejoin();
}

static void button_type_code(const generic_button *button)
{
    coop_close();
    set_page(PAGE_CODE);
}

static void button_details(const generic_button *button)
{
    set_page(PAGE_DETAILS);
}

static void button_leave(const generic_button *button)
{
    coop_close(); // forgets how the last attempt ended
}

static void show(int in_city)
{
    set_page(PAGE_MAIN);
    data.in_city = in_city;
    window_type window = {
        WINDOW_COOP,
        in_city ? window_draw_underlying_window : draw_background,
        draw_foreground,
        handle_input
    };
    window_show(&window);
}

void window_coop_show(void)
{
    show(0);
}

void window_coop_show_in_city(void)
{
    show(1);
}
