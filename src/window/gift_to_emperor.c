#include "gift_to_emperor.h"

#include "city/emperor.h"
#include "game/command.h"
#include "game/resource.h"
#include "graphics/button.h"
#include "graphics/generic_button.h"
#include "graphics/graphics.h"
#include "graphics/image.h"
#include "graphics/lang_text.h"
#include "graphics/panel.h"
#include "graphics/text.h"
#include "graphics/window.h"
#include "input/input.h"
#include "window/advisors.h"

static void button_set_gift(const generic_button *button);
static void button_send_gift(const generic_button *button);
static void button_cancel(const generic_button *button);

static generic_button buttons[] = {
    {120, 213, 428, 20, button_set_gift, 0, 1},
    {120, 233, 428, 20, button_set_gift, 0, 2},
    {120, 253, 428, 20, button_set_gift, 0, 3},
    {118, 336, 260, 20, button_send_gift},
    {400, 336, 160, 20, button_cancel},
};

static unsigned int focus_button_id;

static int selected_gift;
// which gift of each size was on offer when the window opened: sending one moves its size on
static int offered_gifts[GIFT_LAVISH + 1];

static void init(void)
{
    // start from the last gift sent, or the largest smaller one that can be afforded
    selected_gift = city_emperor_selected_gift_size();
    while (selected_gift > GIFT_MODEST && !city_emperor_can_send_gift(selected_gift)) {
        selected_gift--;
    }
    for (int size = GIFT_MODEST; size <= GIFT_LAVISH; size++) {
        offered_gifts[size] = city_emperor_get_gift(size)->id;
    }
}

static int a_gift_was_sent(void)
{
    for (int size = GIFT_MODEST; size <= GIFT_LAVISH; size++) {
        if (city_emperor_get_gift(size)->id != offered_gifts[size]) {
            return 1;
        }
    }
    return 0;
}

static void draw_background(void)
{
    window_advisors_draw_dialog_background();

    graphics_in_dialog();

    outer_panel_draw(96, 144, 30, 15);
    image_draw(resource_get_data(RESOURCE_DENARII)->image.icon, 112, 160, COLOR_MASK_NONE, SCALE_NONE);
    lang_text_draw_centered(52, 69, 144, 160, 416, FONT_LARGE_BLACK);

    int width = lang_text_draw(52, 50, 144, 304, FONT_NORMAL_BLACK);
    lang_text_draw_amount(8, 4, city_emperor_months_since_gift(), 144 + width, 304, FONT_NORMAL_BLACK);
    lang_text_draw_centered(13, 4, 400, 341, 160, FONT_NORMAL_BLACK);

    graphics_reset_dialog();
}

static void draw_foreground(void)
{
    graphics_in_dialog();
    inner_panel_draw(112, 208, 28, 5);

    if (city_emperor_can_send_gift(GIFT_MODEST)) {
        const emperor_gift *gift = city_emperor_get_gift(GIFT_MODEST);
        lang_text_draw(52, 63, 128, 218, FONT_NORMAL_WHITE);
        font_t font = focus_button_id == 1 ? FONT_NORMAL_RED : FONT_NORMAL_WHITE;
        int width = lang_text_draw(52, 51 + gift->id, 224, 218, font);
        text_draw_money(city_emperor_gift_cost(GIFT_MODEST), 224 + width, 218, font);
        if (selected_gift == GIFT_MODEST) {
            button_border_draw(120, 211, 428, 24, 1);
        }
    } else {
        lang_text_draw_multiline(52, 70, 160, 224, 352, FONT_NORMAL_WHITE);
    }
    if (city_emperor_can_send_gift(GIFT_GENEROUS)) {
        const emperor_gift *gift = city_emperor_get_gift(GIFT_GENEROUS);
        lang_text_draw(52, 64, 128, 238, FONT_NORMAL_WHITE);
        font_t font = focus_button_id == 2 ? FONT_NORMAL_RED : FONT_NORMAL_WHITE;
        int width = lang_text_draw(52, 55 + gift->id, 224, 238, font);
        text_draw_money(city_emperor_gift_cost(GIFT_GENEROUS), 224 + width, 238, font);
        if (selected_gift == GIFT_GENEROUS) {
            button_border_draw(120, 231, 428, 24, 1);
        }
    }
    if (city_emperor_can_send_gift(GIFT_LAVISH)) {
        const emperor_gift *gift = city_emperor_get_gift(GIFT_LAVISH);
        lang_text_draw(52, 65, 128, 258, FONT_NORMAL_WHITE);
        font_t font = focus_button_id == 3 ? FONT_NORMAL_RED : FONT_NORMAL_WHITE;
        int width = lang_text_draw(52, 59 + gift->id, 224, 258, font);
        text_draw_money(city_emperor_gift_cost(GIFT_LAVISH), 224 + width, 258, font);
        if (selected_gift == GIFT_LAVISH) {
            button_border_draw(120, 251, 428, 24, 1);
        }
    }
    // can give at least one type
    if (city_emperor_can_send_gift(GIFT_MODEST)) {
        lang_text_draw_centered(52, 66 + selected_gift, 118, 341, 260, FONT_NORMAL_BLACK);
        button_border_draw(118, 336, 260, 20, focus_button_id == 4);
    }
    button_border_draw(400, 336, 160, 20, focus_button_id == 5);

    graphics_reset_dialog();
}

static void handle_input(const mouse *m, const hotkeys *h)
{
    // in co-op the other player may send a gift while this one is choosing
    if (a_gift_was_sent()) {
        window_advisors_show();
        return;
    }
    if (generic_buttons_handle_mouse(mouse_in_dialog(m), 0, 0, buttons, 5, &focus_button_id)) {
        return;
    }
    if (input_go_back_requested(m, h)) {
        window_advisors_show();
    }
}

static void button_set_gift(const generic_button *button)
{
    int gift_id = button->parameter1;
    int size = gift_id - 1;
    if (city_emperor_gift_cost(size) <= city_emperor_personal_savings()) {
        selected_gift = size;
        window_invalidate();
    }
}

static void button_send_gift(const generic_button *button)
{
    if (city_emperor_can_send_gift(GIFT_MODEST)) {
        game_command_issue(GAME_COMMAND_SEND_GIFT, selected_gift, 0);
        window_advisors_show();
    }
}

static void button_cancel(const generic_button *button)
{
    window_advisors_show();
}

void window_gift_to_emperor_show(void)
{
    window_type window = {
        WINDOW_GIFT_TO_EMPEROR,
        draw_background,
        draw_foreground,
        handle_input
    };
    init();
    window_show(&window);
}
