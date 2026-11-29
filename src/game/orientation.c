#include "orientation.h"

#include "city/view.h"
#include "city/warning.h"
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
