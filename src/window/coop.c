#include "coop.h"

#include "core/config.h"
#include "core/encoding.h"
#include "core/file.h"
#include "core/image_group.h"
#include "core/string.h"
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
#include "translation/translation.h"
#include "window/main_menu.h"
#include "window/text_input.h"

#include <stdio.h>
#include <string.h>

#define ADDRESS_CHARS "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:_"
#define MAX_WAYS_SHOWN 4
#define SHOW_SECONDS_AFTER_MILLIS 2000

static void button_name(const generic_button *button);
static void button_host(const generic_button *button);
static void button_address(const generic_button *button);
static void button_join(const generic_button *button);
static void button_accept_files(const generic_button *button);
static void button_record(const generic_button *button);
static void button_choose_city(const generic_button *button);
static void button_return(const generic_button *button);
static void button_wait(const generic_button *button);
static void button_stop(const generic_button *button);
static void button_back(const generic_button *button);
static void button_rejoin(const generic_button *button);
static void button_leave(const generic_button *button);

// one set for each thing the player can be doing
static generic_button start_buttons[] = {
    {192, 80, 256, 25, button_name, 0, TR_COOP_SET_NAME},
    {192, 112, 256, 25, button_host, 0, TR_COOP_HOST},
    {192, 164, 256, 25, button_address, 0, TR_COOP_ADDRESS_HINT},
    {144, 193, 352, 26, button_accept_files, 0, TR_COOP_ACCEPT_FILES},
    {192, 224, 256, 25, button_join, 0, TR_COOP_JOIN},
    {192, 260, 256, 25, button_record, 0, TR_COOP_RECORD},
    {192, 378, 256, 25, button_back, 0, TR_COOP_BACK},
};

// The last one, a box to tick with its text beside it, is only there while no guest has joined
static generic_button host_buttons[] = {
    {192, 84, 256, 25, button_choose_city, 0, TR_COOP_CHOOSE_CITY},
    {192, 378, 256, 25, button_stop, 0, TR_COOP_STOP},
    {144, 266, 352, 40, button_wait, 0, TR_COOP_WAIT_FOR_GUEST},
};

static generic_button host_in_city_buttons[] = {
    {192, 84, 256, 25, button_return, 0, TR_COOP_RETURN_TO_CITY},
    {192, 378, 256, 25, button_stop, 0, TR_COOP_STOP},
    {144, 266, 352, 40, button_wait, 0, TR_COOP_WAIT_FOR_GUEST},
};

static generic_button guest_buttons[] = {
    {192, 378, 256, 25, button_stop, 0, TR_BUTTON_CANCEL},
};

// After joining has come to nothing. The first is not there when trying again cannot help.
static generic_button ended_buttons[] = {
    {192, 340, 256, 25, button_rejoin, 0, TR_COOP_TRY_AGAIN},
    {192, 378, 256, 25, button_leave, 0, TR_COOP_BACK},
};

static generic_button lost_buttons[] = {
    {192, 340, 256, 25, button_rejoin, 0, TR_COOP_JOIN_AGAIN},
    {192, 378, 256, 25, button_leave, 0, TR_COOP_BACK},
};

static generic_button recording_buttons[] = {
    {192, 84, 256, 25, button_choose_city, 0, TR_COOP_CHOOSE_CITY},
    {192, 378, 256, 25, button_stop, 0, TR_COOP_STOP_RECORDING},
};

static generic_button recording_in_city_buttons[] = {
    {192, 84, 256, 25, button_return, 0, TR_COOP_RETURN_TO_CITY},
    {192, 378, 256, 25, button_stop, 0, TR_COOP_STOP_RECORDING},
};

static struct {
    unsigned int focus_button_id;
    translation_key error;
    int in_city; // opened over the host's city rather than from the main menu
} data;

static generic_button *current_buttons(unsigned int *num_buttons)
{
    if (coop_is_recording()) {
        *num_buttons = sizeof(recording_buttons) / sizeof(generic_button);
        return data.in_city ? recording_in_city_buttons : recording_buttons;
    }
    if (coop_can_rejoin()) {
        generic_button *buttons = coop_lost_city() ? lost_buttons : ended_buttons;
        net_link_status status;
        coop_connection(&status);
        *num_buttons = sizeof(ended_buttons) / sizeof(generic_button);
        if (status.end == NET_END_BAD_INPUT) {
            *num_buttons -= 1;
            buttons++;
        }
        return buttons;
    }
    if (coop_get_status() == COOP_OFF) {
        *num_buttons = sizeof(start_buttons) / sizeof(generic_button);
        return start_buttons;
    }
    if (coop_is_guest()) {
        *num_buttons = sizeof(guest_buttons) / sizeof(generic_button);
        return guest_buttons;
    }
    *num_buttons = sizeof(host_buttons) / sizeof(generic_button);
    if (coop_is_connected() || !coop_can_wait_for_guest()) {
        *num_buttons -= 1;
    }
    return data.in_city ? host_in_city_buttons : host_buttons;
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

// How a guest can get in: the addresses of this computer, without the port if it is the usual one
static void draw_ways(void)
{
    net_listener_status status;
    if (!coop_hosting(&status) || !status.num_ways) {
        return;
    }
    text_draw_centered(translation_for(TR_COOP_OWN_ADDRESS), 112, 168, 416, FONT_NORMAL_BLACK, 0);
    int shown = 0;
    for (int i = 0; i < status.num_ways && shown < MAX_WAYS_SHOWN; i++) {
        net_way way;
        if (!coop_hosting_way(i, &way)) {
            continue;
        }
        char *colon = strrchr(way.text, ':');
        if (way.kind == NET_WAY_ADDRESS && colon && strcmp(colon + 1, COOP_DEFAULT_PORT) == 0) {
            *colon = 0;
        }
        text_draw_centered(string_from_ascii(way.text), 112, 188 + 18 * shown++, 416, FONT_NORMAL_BLACK, 0);
    }
}

static void draw_connecting(const net_link_status *status)
{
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
}

// Joining came to nothing, or what it brought has ended
static void draw_ended(void)
{
    net_link_status status;
    coop_connection(&status);
    draw_message(coop_lost_city() ? TR_COOP_CONNECTION_LOST : TR_COOP_COULD_NOT_CONNECT, 100);
    translation_key why = 0;
    switch (status.end) {
        case NET_END_PEER: why = TR_COOP_END_PEER; break;
        case NET_END_SILENT: why = TR_COOP_END_SILENT; break;
        case NET_END_BAD_INPUT: why = TR_COOP_END_BAD_INPUT; break;
        case NET_END_NOT_FOUND: why = TR_COOP_END_NOT_FOUND; break;
        case NET_END_REFUSED: why = TR_COOP_END_REFUSED; break;
        case NET_END_UNREACHABLE: why = TR_COOP_END_UNREACHABLE; break;
        case NET_END_SERVER_UNSET: why = TR_COOP_END_SERVER_UNSET; break;
        case NET_END_SERVER_SILENT: why = TR_COOP_END_SERVER_SILENT; break;
        case NET_END_SERVER_REFUSED: why = TR_COOP_END_SERVER_REFUSED; break;
        case NET_END_NO_HOST: why = TR_COOP_END_NO_HOST; break;
        case NET_END_WRONG_CODE: why = TR_COOP_END_WRONG_CODE; break;
        case NET_END_CODE_USED_UP: why = TR_COOP_END_CODE_USED_UP; break;
        case NET_END_VERSION: why = TR_COOP_END_VERSION; break;
        case NET_END_LOCAL: why = TR_COOP_END_LOCAL; break;
        default: break;
    }
    if (why) {
        draw_message(why, 150);
    } else if (coop_end_reason()) {
        // the game ended it, and says why itself
        draw_end_reason(150);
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
        return;
    }
    draw_message(TR_COOP_JOIN_NOW_OR_LATER, 124);
    draw_ways();
    // why the last one to join has gone
    if (coop_end_reason()) {
        draw_end_reason(312);
    }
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

static void draw_foreground(void)
{
    graphics_in_dialog();
    // drawn each time, as what it says changes when the other player arrives or leaves
    outer_panel_draw(112, 32, 26, 25);
    text_draw_centered(translation_for(TR_MAIN_MENU_COOP), 112, 50, 416, FONT_LARGE_BLACK, 0);

    unsigned int num_buttons;
    generic_button *buttons = current_buttons(&num_buttons);
    const char *address = config_get_string(CONFIG_STRING_COOP_ADDRESS);

    if (buttons == start_buttons) {
        text_draw_centered(translation_for(TR_COOP_ADDRESS), 112, 144, 416, FONT_NORMAL_BLACK, 0);
        draw_last_outcome();
    } else if (coop_is_recording()) {
        draw_recording();
    } else if (buttons == guest_buttons) {
        draw_guest();
    } else if (coop_can_rejoin()) {
        draw_ended();
    } else {
        draw_host();
    }

    for (unsigned int i = 0; i < num_buttons; i++) {
        const generic_button *b = &buttons[i];
        if (b->left_click_handler == button_wait || b->left_click_handler == button_accept_files) {
            int checked = b->left_click_handler == button_wait ?
                coop_waits_for_guest() : config_get(CONFIG_COOP_ACCEPT_FILES);
            draw_checkbox(b, checked, data.focus_button_id == i + 1);
            continue;
        }
        large_label_draw_custom_size(b->x, b->y, b->width, b->height);
        if (data.focus_button_id == i + 1) {
            graphics_shade_rect(b->x, b->y, b->width, b->height, 2);
        }
        const uint8_t *label = translation_for(b->parameter1);
        if (b->left_click_handler == button_address && *address) {
            label = string_from_ascii(address);
        } else if (b->left_click_handler == button_name) {
            uint8_t name[COOP_NAME_LENGTH];
            coop_name_get_own(name);
            label = coop_name_text(TR_COOP_NAME, TR_COOP_SET_NAME, name, b->width - 16);
        }
        text_draw_centered(label, b->x, b->y + 7, b->width, FONT_NORMAL_GREEN, 0);
    }
    graphics_reset_dialog();
}

static void handle_input(const mouse *m, const hotkeys *h)
{
    unsigned int num_buttons;
    generic_button *buttons = current_buttons(&num_buttons);
    if (generic_buttons_handle_mouse(mouse_in_dialog(m), 0, 0, buttons, num_buttons, &data.focus_button_id)) {
        return;
    }
    if (input_go_back_requested(m, h)) {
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
    data.error = coop_host(COOP_DEFAULT_PORT) ? 0 : TR_COOP_HOST_FAILED;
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
    data.error = *typed && (coop_join(address) || coop_can_rejoin()) ? 0 : TR_COOP_JOIN_FAILED;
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

static void button_rejoin(const generic_button *button)
{
    // whether it starts or not, the screen then shows how it stands
    coop_rejoin();
}

static void button_leave(const generic_button *button)
{
    coop_close(); // forgets how the last attempt ended
}

static void show(int in_city)
{
    data.focus_button_id = 0;
    data.error = 0;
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
