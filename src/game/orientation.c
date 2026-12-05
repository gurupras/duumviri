#include "orientation.h"

#include "building/construction.h"
#include "city/view.h"
#include "city/warning.h"
#include "core/direction.h"
#include "game/command.h"
#include "map/orientation.h"
#include "widget/minimap.h"

static int warning_slot;

static void turn(int right)
{
    int own_view = city_view_is_own();
    // what this player is dragging was drawn for the side they turn away from, and so was what is
    // kept of the map under it
    if (own_view) {
        building_construction_lift_preview();
    }
    if (right) {
        city_view_rotate_right();
    } else {
        city_view_rotate_left();
    }
    map_orientation_change(right);
    widget_minimap_invalidate();
    if (own_view) {
        building_construction_redraw_preview();
    }
}

void game_orientation_rotate_left(void)
{
    turn(0);
    warning_slot = city_warning_show(WARNING_ORIENTATION, warning_slot);
}

void game_orientation_rotate_right(void)
{
    turn(1);
    warning_slot = city_warning_show(WARNING_ORIENTATION, warning_slot);
}

void game_orientation_face(int orientation)
{
    int x, y;
    city_view_get_camera(&x, &y);
    while (city_view_orientation() != orientation) {
        turn((orientation - city_view_orientation() + DIR_8_NONE) % DIR_8_NONE == DIR_6_LEFT);
    }
    city_view_set_camera(x, y);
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
