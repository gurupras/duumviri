#include "victory_dialog.h"

#include "assets/assets.h"
#include "city/victory.h"
#include "city/warning.h"
#include "game/campaign.h"
#include "game/command.h"
#include "graphics/generic_button.h"
#include "graphics/graphics.h"
#include "graphics/image.h"
#include "graphics/lang_text.h"
#include "graphics/panel.h"
#include "graphics/text.h"
#include "graphics/window.h"
#include "net/coop.h"
#include "scenario/property.h"
#include "sound/music.h"
#include "translation/translation.h"
#include "window/city.h"

#define MAX_RANK 10

static void button_accept(const generic_button *button);
static void button_continue_governing(const generic_button *button);
static void button_wait(const generic_button *button);

static generic_button victory_buttons[] = {
    {32, 112, 480, 20, button_accept},
    {32, 144, 480, 20, button_continue_governing, 0, 24, 0},
    {32, 176, 480, 20, button_continue_governing, 0, 60, 0},
};

// for a co-op guest, who can only put the dialog away
static generic_button guest_buttons[] = {
    {32, 112, 480, 20, button_wait},
};

static unsigned int focus_button_id = 0;
static int shown_for_a_decision;

static void draw_background(void)
{
    window_draw_underlying_window();
    graphics_in_dialog();

    outer_panel_draw(48, 128, 34, 15);
    const campaign_mission_info *mission = game_campaign_get_current_mission(scenario_campaign_mission());

    if (!mission || mission->next_rank <= CAMPAIGN_NO_RANK || mission->next_rank == scenario_campaign_rank()) {
        lang_text_draw_centered(62, 0, 48, 159, 544, FONT_LARGE_BLACK);
    } else {
        if (mission->next_rank < 10) {
            lang_text_draw_centered(62, 0, 48, 144, 544, FONT_LARGE_BLACK);
            lang_text_draw_centered(62, 2, 48, 175, 544, FONT_NORMAL_BLACK);
            lang_text_draw_centered(32, mission->next_rank, 48, 194, 544, FONT_LARGE_BLACK);
        } else {
            text_draw_centered(scenario_player_name(), 48, 144, 512, FONT_LARGE_BLACK, 0);
            lang_text_draw_multiline(62, 26, 140, 175, 360, FONT_NORMAL_BLACK);
        }
    }

    graphics_reset_dialog();
}

static void draw_guest_foreground(void)
{
    large_label_draw(80, 240, 30, focus_button_id == 1);
    lang_text_draw_centered(CUSTOM_TRANSLATION, TR_BUTTON_OK, 80, 246, 480, FONT_NORMAL_GREEN);
    text_draw_centered(translation_for(TR_COOP_HOST_DECIDES), 64, 288, 512, FONT_NORMAL_BLACK, 0);
}

static void draw_foreground(void)
{
    graphics_in_dialog();

    if (coop_is_guest()) {
        draw_guest_foreground();
    } else if (city_victory_state() == VICTORY_STATE_WON) {
        int image_id = assets_get_image_id("UI", "Victory_Banner");
        image_draw(image_id, 88, 137, COLOR_MASK_NONE, SCALE_NONE);
        image_draw(image_id, 512, 137, COLOR_MASK_NONE, SCALE_NONE);
        large_label_draw(80, 240, 30, focus_button_id == 1);
        const campaign_mission_info *mission = game_campaign_get_current_mission(scenario_campaign_mission());
        if (!mission || mission->next_rank <= CAMPAIGN_NO_RANK || mission->next_rank == scenario_campaign_rank()) {
            lang_text_draw_centered(44, 16, 80, 246, 480, FONT_NORMAL_GREEN);
        } else {
            if (mission->next_rank < 10) {
                lang_text_draw_centered(62, 3, 80, 246, 480, FONT_NORMAL_GREEN);
            } else {
                lang_text_draw_centered(62, 27, 80, 246, 480, FONT_NORMAL_GREEN);
            }
        }
        if (!game_campaign_is_original() || scenario_campaign_rank() >= 2) {
            // Continue for 2/5 years
            large_label_draw(80, 272, 30, focus_button_id == 2);
            lang_text_draw_centered(62, 4, 80, 278, 480, FONT_NORMAL_GREEN);

            large_label_draw(80, 304, 30, focus_button_id == 3);
            lang_text_draw_centered(62, 5, 80, 310, 480, FONT_NORMAL_GREEN);
        }
    } else {
        // lost
        large_label_draw(80, 224, 30, focus_button_id == 1);
        lang_text_draw_centered(62, 6, 80, 230, 480, FONT_NORMAL_GREEN);
    }
    graphics_reset_dialog();
}

static void handle_input(const mouse *m, const hotkeys *h)
{
    // the other player of a co-op game has decided
    if (shown_for_a_decision && !city_victory_awaits_decision()) {
        window_city_show();
        sound_music_update(1);
        return;
    }
    if (coop_is_guest()) {
        generic_buttons_handle_mouse(mouse_in_dialog(m), 48, 128, guest_buttons, 1, &focus_button_id);
        return;
    }
    int num_buttons;
    if (scenario_campaign_rank() >= 2 || !game_campaign_is_original()) {
        num_buttons = 3;
    } else {
        num_buttons = 1;
    }
    generic_buttons_handle_mouse(mouse_in_dialog(m), 48, 128, victory_buttons, num_buttons, &focus_button_id);
}

static void button_accept(const generic_button *button)
{
    game_command_issue(GAME_COMMAND_ACCEPT_VICTORY, 0, 0);
    window_city_show();
}

static void button_continue_governing(const generic_button *button)
{
    int months = button->parameter1;
    game_command_issue(GAME_COMMAND_CONTINUE_GOVERNING, months, 0);
    window_city_show();
    sound_music_update(1);
}

static void button_wait(const generic_button *button)
{
    window_city_show();
    sound_music_update(1);
    city_warning_show_custom(translation_for(TR_COOP_WAITING_FOR_HOST), NEW_WARNING_SLOT);
}

void window_victory_dialog_show(void)
{
    window_type window = {
        WINDOW_VICTORY_DIALOG,
        draw_background,
        draw_foreground,
        handle_input
    };
    shown_for_a_decision = city_victory_awaits_decision();
    window_show(&window);
}
