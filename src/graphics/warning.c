#include "warning.h"

#include "city/warning.h"
#include "game/state.h"
#include "graphics/image.h"
#include "graphics/panel.h"
#include "graphics/screen.h"
#include "graphics/text.h"
#include "graphics/window.h"
#include "net/coop.h"
#include "net/coop_name.h"
#include "translation/translation.h"

static const int TOP_OFFSETS[] = { 30, 55, 80, 105, 130 };

static int determine_width(const uint8_t *text)
{
    int width = text_get_width(text, FONT_NORMAL_BLACK);
    if (width <= 100) {
        return 200;
    } else if (width <= 200) {
        return 300;
    } else if (width <= 300) {
        return 400;
    } else {
        return 460;
    }
}

static void draw_label(const uint8_t *text, int center, int top_offset)
{
    int box_width = determine_width(text);
    label_draw(center - box_width / 2 + 1, top_offset, box_width / BLOCK_SIZE + 1, 1);
    if (box_width < 460) {
        // ornaments at the side
        image_draw(image_group(GROUP_CONTEXT_ICONS) + 15, center - box_width / 2 + 2, top_offset + 2,
            COLOR_MASK_NONE, SCALE_NONE);
        image_draw(image_group(GROUP_CONTEXT_ICONS) + 15, center + box_width / 2 - 30, top_offset + 2,
            COLOR_MASK_NONE, SCALE_NONE);
    }
    text_draw_centered(text, center - box_width / 2 + 1, top_offset + 4, box_width, FONT_NORMAL_WHITE, 0);
}

void warning_draw(void)
{
    // stays over whatever the host is looking at, as long as it keeps the other player out of the city
    // not over an open menu, whose bar and lists are where the label goes
    if (coop_guest_is_kept_out() && !window_is(WINDOW_TOP_MENU)) {
        draw_label(coop_name_text(TR_COOP_NAMED_WAITS_FOR_MAP, TR_COOP_GUEST_WAITS_FOR_MAP, coop_other_name(), 440),
            screen_width() / 2, 4);
    }
    if (!window_is(WINDOW_BUILDING_INFO) && !window_is(WINDOW_CITY) && !window_is(WINDOW_EDITOR_MAP)) {
        city_warning_clear_all();
        return;
    }

    int center = (screen_width() - 180) / 2;
    for (int i = 0; i < 5; i++) {
        const uint8_t *text = city_warning_get(i);
        if (!text) {
            continue;
        }
        int top_offset = TOP_OFFSETS[i];
        if (game_state_is_paused()) {
            top_offset += 70;
        }
        draw_label(text, center, top_offset);
    }
    city_warning_clear_outdated();
}
