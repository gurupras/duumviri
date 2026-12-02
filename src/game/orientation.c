#include "orientation.h"

#include "city/view.h"
#include "city/warning.h"
#include "core/direction.h"
#include "game/command.h"
#include "map/orientation.h"
#include "widget/minimap.h"

static int warning_slot;

void game_orientation_rotate_left(void)
{
    city_view_rotate_left();
    map_orientation_change(0);
    widget_minimap_invalidate();
    warning_slot = city_warning_show(WARNING_ORIENTATION, warning_slot);
}

void game_orientation_rotate_right(void)
{
    city_view_rotate_right();
    map_orientation_change(1);
    widget_minimap_invalidate();
    warning_slot = city_warning_show(WARNING_ORIENTATION, warning_slot);
}

void game_orientation_request(int orientation)
{
    if (!city_view_is_own()) {
        game_command_issue(GAME_COMMAND_SET_MAP_ORIENTATION, orientation, 0);
        return;
    }
    if (orientation == city_view_orientation()) {
        return;
    }
    if ((orientation - city_view_orientation() + DIR_8_NONE) % DIR_8_NONE == DIR_6_LEFT) {
        game_orientation_rotate_right();
    } else {
        while (city_view_orientation() != orientation) {
            game_orientation_rotate_left();
        }
    }
}
