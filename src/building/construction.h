#ifndef BUILDING_CONSTRUCTION_H
#define BUILDING_CONSTRUCTION_H

#include "building/construction_clear.h"
#include "building/rotation.h"
#include "building/type.h"
#include "figure/type.h"
#include "map/grid.h"

typedef enum {
    AUTO_CYCLE_GROUP_TEMPLES,
    AUTO_CYCLE_GROUP_GARDENS,
    AUTO_CYCLE_GROUP_MAX
} auto_cycle_group;

void building_construction_reset_cycle_steps(void);

int building_construction_cycle_forward(void);

int building_construction_cycle_back(void);

int building_construction_type_can_cycle(building_type type);

int building_construction_type_num_cycles(building_type type);

int building_construction_type_cycle_steps(building_type type);

int building_construction_type_cycled_steps(building_type type);

void building_construction_set_cost(int cost);

void building_construction_set_type(building_type type, int setup_rotation);

void building_construction_clear_type(void);

int building_construction_is_auto_cycling(auto_cycle_group group);

void building_construction_toggle_auto_cycle(auto_cycle_group group);

int building_construction_can_rotate(void);

building_type building_construction_type(void);

int building_construction_cost(void);

int building_construction_size(int *x, int *y);

int building_construction_in_progress(void);

void building_construction_start(int x, int y, int grid_offset);

int building_construction_is_updatable(void);

void building_construction_cancel(void);

/** Whether this player has a drag going, also while its preview is lifted for a step of a shared city */
int building_construction_player_is_dragging(void);

/** Ends a drag in a shared city without building anything, keeping the tool and its rotation */
void building_construction_abandon_drag(void);

void building_construction_update(int x, int y, int grid_offset);

/**
 * Tells whether the city is shared with another player. While it is, cancelling a drag leaves no
 * trace on the map, undo is not available, and nothing but pausing stops time.
 */
void building_construction_set_shared(int shared);

/**
 * Takes everything this player is previewing off the map, so that the game state is the same as if
 * there had been no preview. In a shared city this has to be done before every tick and command,
 * and a drag has to be cancelled before another city is loaded. A drag in progress is set aside
 * until building_construction_redraw_preview(), which leaves the module free for commands that
 * build something.
 */
void building_construction_lift_preview(void);

/** Continues the drag set aside by building_construction_lift_preview() and draws its preview again */
void building_construction_redraw_preview(void);

figure_type building_construction_nearby_enemy_type(grid_slice *slice);

void building_construction_offset_start_from_orientation(int *x, int *y, int size);

/** @return Whether the placement went ahead */
int building_construction_place(void);

/** Everything needed to build, on any machine, what a player dragged out */
typedef struct {
    building_type type;
    int start_grid_offset;
    int end_grid_offset;
    building_rotation_settings rotation;
    building_construction_question confirmed; // the question the player said yes to, if any
} building_construction_order;

/**
 * Ends a drag without building anything: takes the preview off the map and describes what would have
 * been built, so that it can be built later, here and on other machines.
 * @return Whether there was a drag to release
 */
int building_construction_release(building_construction_order *order);

/**
 * Builds what was ordered, whatever this player has selected or is previewing, which both stay as
 * they were. Shows no questions. The order has to name a type and tiles inside the map.
 * In a shared city the player who gave the order can then undo it.
 * @return Whether the city changed. If nothing could be built it did not, unless animals resting
 *         there were told to move or vegetation had already been cleared away.
 */
int building_construction_execute(const building_construction_order *order, int player);

int building_construction_is_shared(void);

int building_construction_can_place_on_terrain(int x, int y, int *warning_id);

void building_construction_record_view_position(int view_x, int view_y, int grid_offset);
void building_construction_get_view_position(int *view_x, int *view_y);
int building_construction_get_start_grid_offset(void);

void building_construction_reset_draw_as_constructing(void);
int building_construction_draw_as_constructing(void);
/** @brief to place a single wall tile at the given grid offset. since walls are being moved to building category,
* Every tile should be handled separately with individual building IDs
*/
int building_construction_place_wall(int grid_offset);

#endif // BUILDING_CONSTRUCTION_H


