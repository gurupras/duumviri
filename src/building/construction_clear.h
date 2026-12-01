#ifndef BUILDING_CONSTRUCTION_CLEAR_H
#define BUILDING_CONSTRUCTION_CLEAR_H

#define BUILDING_CONSTRUCTION_CLEAR_LAND_INTERRUPTED ((unsigned int) -1)

#include "building/type.h"
#include "graphics/color.h"

/** What a player has to say yes to before clearing or repairing goes all the way */
typedef enum {
    BUILDING_CONSTRUCTION_ASK_NOTHING,
    BUILDING_CONSTRUCTION_ASK_DELETE_FORT,
    BUILDING_CONSTRUCTION_ASK_DELETE_MONUMENT,
    BUILDING_CONSTRUCTION_ASK_DELETE_BRIDGE,
    BUILDING_CONSTRUCTION_ASK_REPAIR,
    BUILDING_CONSTRUCTION_ASK_MAX
} building_construction_question;

/**
 * Selects how many tiles would be cleared by clear land
 * @param x_start Start X
 * @param y_start Start Y
 * @param x_end End X
 * @param y_end End Y
 * @return Number of tiles cleared
 */
unsigned int building_construction_clear_select(int x_start, int y_start, int x_end, int y_end);

/**
 * Clears land
 * @param x_start Start X
 * @param y_start Start Y
 * @param x_end End X
 * @param y_end End Y
 * @return Number of tiles cleared
 */
unsigned int building_construction_clear_land(int x_start, int y_start, int x_end, int y_end);

/**
 * Gets the color used for highlighting clearing or repairing land
 * @return Color
 */
color_t building_construction_clear_color(void);

/**
 *@brief Repairs land and buildings on that land.
 *
 * @param measure_only if `1`, the function only calculates the cost and number of buildings that would be repaired without actually performing the repairs.
 * @param x_start Start X
 * @param y_start Start Y
 * @param x_end End X
 * @param y_end End Y
 * @param buildings_count Pointer to store the number of buildings that would be repaired
 * @return The total cost of repairs
 */
int building_construction_repair_land(int measure_only, int x_start, int y_start, int x_end, int y_end, int *buildings_count);

/**
 * Shows the question that clearing or repairing an area raises, if it raises one, without building
 * anything.
 *
 * @param type BUILDING_CLEAR_LAND or BUILDING_REPAIR_LAND
 * @param answered Called with the question if the player says yes, and with
 *                 BUILDING_CONSTRUCTION_ASK_NOTHING otherwise
 * @return Whether a question was shown. If not, answered is not called.
 */
int building_construction_clear_ask(building_type type, int x_start, int y_start, int x_end, int y_end,
    void (*answered)(building_construction_question confirmed));

/**
 * Redraws the ground of an area and of the surroundings it touches, after what stands there has
 * changed, and works out anew where figures can go
 *
 * @param margin Tiles around the area that changed as well
 */
void building_construction_clear_update_ground(int x_min, int y_min, int x_max, int y_max, int margin);

/**
 * Redraws the walls and other connected buildings around an area. Buildings that are going away have
 * to be gone by now for them to connect rightly.
 */
void building_construction_clear_update_walls(int x_min, int y_min, int x_max, int y_max, int margin);

/**
 * While deferred, clearing and repairing show no questions: whatever would have raised one waits for
 * building_construction_clear_answer(), which has to follow before anything else is cleared.
 */
void building_construction_clear_set_deferred(int deferred);

/**
 * Answers the question that is waiting, if any. It counts as a yes only if it is the question that
 * was confirmed.
 */
void building_construction_clear_answer(building_construction_question confirmed);

#endif // BUILDING_CONSTRUCTION_CLEAR_H
